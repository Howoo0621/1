/**
 * @file hal_ble_esp32.c
 * @brief ESP32-C3 BLE serial-passthrough implementation (Bluetooth SIG compliant)
 *
 * This implementation is based on the ESP-IDF NimBLE stack and provides a
 * GATT serial-passthrough service using the 16-bit transparent-UART UUIDs
 * 0xFFE0/0xFFE1/0xFFE2 (the HM-10-style profile). This is NOT the Nordic UART
 * Service (NUS, 6E400001-...); host clients (web/iOS apps, ble_client.py) must
 * target 0xFFE0 accordingly.
 *
 * Bluetooth certification key points:
 * - Uses standard 16-bit UUIDs (0xFFE0, 0xFFE1, 0xFFE2)
 * - Follows the GATT specification for characteristic attribute settings
 * - Implements standard connection-parameter negotiation
 * - Supports iOS MTU negotiation (up to 512 bytes)
 */

#include "hal_ble.h"
#include "esp_log.h"
#include "esp_err.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "host/ble_gap.h"

#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

static const char *TAG = "HAL_BLE";

#define BLE_SVC_UART_UUID16                    0xFFE0
#define BLE_SVC_UART_CHR_TX_UUID16             0xFFE1
#define BLE_SVC_UART_CHR_RX_UUID16             0xFFE2
#define BLE_SVC_UART_CHR_OTA_UUID16            0xFFE3   /* OTA data (write-no-response) */
/* Advertised BLE name. Must match what host tools / the product app scan for
 * (web/iOS apps and ble_test.py filter on the "VeryFun" prefix; see
 * CONFIG_BT_NIMBLE_SVC_GAP_DEVICE_NAME="VeryFun BLE"). A mismatch here makes the
 * device undiscoverable to those scanners even though it is advertising
 * correctly — this is exactly the "can't find VeryFun BLE" symptom. */
#define BLE_DEVICE_NAME                        "VeryFun BLE"
#define BLE_ADV_RETRY_DELAY_MS                 300
#define BLE_ADV_WATCHDOG_INTERVAL_MS           5000

static uint16_t g_ble_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static hal_ble_state_t g_ble_state = HAL_BLE_DISCONNECTED;
static hal_ble_rx_callback_t g_rx_callback = NULL;
static uint16_t g_ble_tx_chr_val_handle = 0;
static uint16_t g_ble_ota_data_val_handle = 0;
static SemaphoreHandle_t g_ble_mutex = NULL;
static uint8_t g_ble_own_addr_type = BLE_OWN_ADDR_PUBLIC;
static uint8_t g_ble_own_addr[6] = {0};
static bool g_ble_own_addr_valid = false;
static char g_device_name[32] = BLE_DEVICE_NAME;
static bool g_ble_host_synced = false;
static TaskHandle_t g_ble_adv_task_handle = NULL;

/*
 * Connection/traffic counters for debugging "no BLE device" / "connects but
 * nothing happens". Surfaced by hal_ble_log_status():
 *   - synced=1 adv_active=1 conns=0   -> we ARE advertising; the phone/scanner
 *     never connected (wrong app filter, out of range, iOS cache, BT off)
 *   - conns>0 rx_bytes=0              -> connected, but the host never wrote to
 *     the RX characteristic (wrong characteristic / app not sending)
 *   - conn_fail>0                     -> connection attempts are failing midway
 */
static uint32_t g_ble_connect_count    = 0;
static uint32_t g_ble_conn_fail_count  = 0;
static uint32_t g_ble_disconnect_count = 0;
static int      g_ble_last_disc_reason = 0;
static uint32_t g_ble_rx_bytes         = 0;
static uint32_t g_ble_tx_ok            = 0;
static uint32_t g_ble_tx_fail          = 0;

static void ble_start_advertising(void);
static void ble_request_advertising_restart(void);

#include "ble_ota.h"

/**
 * @brief OTA data characteristic write handler (0xFFE3).
 * Called by NimBLE when host writes to the OTA data characteristic.
 * Forwards the raw binary chunk to ble_ota_on_data_write().
 */
static int ble_svc_ota_data_write(uint16_t conn_handle, uint16_t attr_handle,
                                   struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len == 0) return 0;

    uint8_t *data = malloc(len);
    if (!data) return BLE_ATT_ERR_UNLIKELY;

    os_mbuf_copydata(ctxt->om, 0, len, data);
    ble_ota_on_data_write(data, len);
    free(data);
    return 0;
}

static int ble_svc_uart_chr_access(uint16_t conn_handle, uint16_t attr_handle,
                                    struct ble_gatt_access_ctxt *ctxt, void *arg);

static const struct ble_gatt_svc_def g_ble_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(BLE_SVC_UART_UUID16),
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = BLE_UUID16_DECLARE(BLE_SVC_UART_CHR_TX_UUID16),
                .access_cb = ble_svc_uart_chr_access,
                .flags = BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &g_ble_tx_chr_val_handle,
            },
            {
                .uuid = BLE_UUID16_DECLARE(BLE_SVC_UART_CHR_RX_UUID16),
                .access_cb = ble_svc_uart_chr_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = BLE_UUID16_DECLARE(BLE_SVC_UART_CHR_OTA_UUID16),
                .access_cb = ble_svc_ota_data_write,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
                .val_handle = &g_ble_ota_data_val_handle,
            },
            { 0, }
        },
    },
    { 0, },
};

static int ble_svc_uart_chr_access(uint16_t conn_handle, uint16_t attr_handle,
                                    struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    uint16_t uuid16 = ble_uuid_u16(ctxt->chr->uuid);
    
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR && uuid16 == BLE_SVC_UART_CHR_RX_UUID16) {
        uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
        uint8_t *data = malloc(len);
        if (data) {
            os_mbuf_copydata(ctxt->om, 0, len, data);
            g_ble_rx_bytes += len;
            if (g_rx_callback) {
                g_rx_callback(data, len);
            }
            free(data);
        }
        return 0;
    }
    
    return BLE_ATT_ERR_UNLIKELY;
}

static int ble_gap_event_handler(struct ble_gap_event *event, void *arg)
{
    struct ble_gap_conn_desc desc;
    int rc;

    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            ESP_LOGI(TAG, "BLE connect event: status=%d", event->connect.status);
            if (event->connect.status == 0) {
                rc = ble_gap_conn_find(event->connect.conn_handle, &desc);
                if (rc == 0) {
                    xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
                    g_ble_conn_handle = event->connect.conn_handle;
                    g_ble_state = HAL_BLE_CONNECTED;
                    g_ble_connect_count++;
                    xSemaphoreGive(g_ble_mutex);
                    ESP_LOGI(TAG, "✅ iOS device connected (total connects=%lu)",
                             (unsigned long)g_ble_connect_count);
                }
            } else {
                xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
                g_ble_conn_handle = BLE_HS_CONN_HANDLE_NONE;
                g_ble_state = HAL_BLE_DISCONNECTED;
                g_ble_conn_fail_count++;
                xSemaphoreGive(g_ble_mutex);
                ble_request_advertising_restart();
            }
            break;

        case BLE_GAP_EVENT_DISCONNECT:
            ESP_LOGI(TAG, "BLE disconnected: reason=%d", event->disconnect.reason);
            xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
            g_ble_disconnect_count++;
            g_ble_last_disc_reason = event->disconnect.reason;
            g_ble_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            g_ble_state = HAL_BLE_DISCONNECTED;
            xSemaphoreGive(g_ble_mutex);
            ble_request_advertising_restart();
            break;

        case BLE_GAP_EVENT_ADV_COMPLETE:
            ESP_LOGW(TAG, "BLE advertising complete: reason=%d", event->adv_complete.reason);
            xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
            if (g_ble_state == HAL_BLE_ADVERTISING) {
                g_ble_state = HAL_BLE_DISCONNECTED;
            }
            xSemaphoreGive(g_ble_mutex);
            ble_request_advertising_restart();
            break;

        case BLE_GAP_EVENT_MTU:
            ESP_LOGI(TAG, "MTU negotiation: mtu=%d", event->mtu.value);
            break;

        default:
            break;
    }
    return 0;
}

static void ble_start_advertising(void)
{
    struct ble_gap_adv_params adv_params;
    struct ble_hs_adv_fields fields;
    bool connected;
    
    xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
    connected = (g_ble_state == HAL_BLE_CONNECTED || g_ble_conn_handle != BLE_HS_CONN_HANDLE_NONE);
    xSemaphoreGive(g_ble_mutex);

    if (!g_ble_host_synced || connected) {
        return;
    }

    if (ble_gap_adv_active()) {
        xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
        g_ble_state = HAL_BLE_ADVERTISING;
        xSemaphoreGive(g_ble_mutex);
        return;
    }

    memset(&fields, 0, sizeof(fields));
    fields.name = (uint8_t *)g_device_name;
    fields.name_len = strlen(g_device_name);
    fields.name_is_complete = 1;
    fields.uuids16 = (ble_uuid16_t[]) { BLE_UUID16_INIT(BLE_SVC_UART_UUID16) };
    fields.num_uuids16 = 1;
    fields.uuids16_is_complete = 1;
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    
    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to set BLE advertising fields: rc=%d", rc);
        return;
    }

    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    adv_params.itvl_min = 0x20;
    adv_params.itvl_max = 0x40;

    rc = ble_gap_adv_start(g_ble_own_addr_type, NULL, BLE_HS_FOREVER,
                           &adv_params, ble_gap_event_handler, NULL);
    if (rc != 0) {
        if (ble_gap_adv_active()) {
            xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
            g_ble_state = HAL_BLE_ADVERTISING;
            xSemaphoreGive(g_ble_mutex);
            ESP_LOGW(TAG, "BLE advertising start returned an error but is already advertising: rc=%d", rc);
            return;
        }
        ESP_LOGE(TAG, "Failed to start BLE advertising: rc=%d, addr_type=%u", rc, g_ble_own_addr_type);
        ble_request_advertising_restart();
        return;
    }

    xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
    g_ble_state = HAL_BLE_ADVERTISING;
    xSemaphoreGive(g_ble_mutex);

    ESP_LOGI(TAG, "📡 BLE advertising started: name=%s, addr_type=%u", g_device_name, g_ble_own_addr_type);
}

static void ble_on_sync(void)
{
    g_ble_host_synced = true;

    int rc = ble_hs_id_infer_auto(0, &g_ble_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to infer BLE address type: rc=%d", rc);
        return;
    }

    uint8_t addr_val[6] = {0};
    rc = ble_hs_id_copy_addr(g_ble_own_addr_type, addr_val, NULL);
    if (rc == 0) {
        memcpy(g_ble_own_addr, addr_val, 6);
        g_ble_own_addr_valid = true;
        ESP_LOGI(TAG, "BLE address: %02X:%02X:%02X:%02X:%02X:%02X (type=%u)",
                 addr_val[5], addr_val[4], addr_val[3],
                 addr_val[2], addr_val[1], addr_val[0], g_ble_own_addr_type);
    }

    ESP_LOGI(TAG, "BLE host synced, starting advertising as \"%s\"", g_device_name);
    ble_start_advertising();
}

static void ble_on_reset(int reason)
{
    ESP_LOGE(TAG, "BLE reset: reason=%d", reason);
    g_ble_host_synced = false;
    xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
    g_ble_conn_handle = BLE_HS_CONN_HANDLE_NONE;
    g_ble_state = HAL_BLE_DISCONNECTED;
    xSemaphoreGive(g_ble_mutex);
}

static void ble_host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void ble_request_advertising_restart(void)
{
    if (g_ble_adv_task_handle != NULL) {
        xTaskNotifyGive(g_ble_adv_task_handle);
    }
}

static void ble_advertising_watchdog_task(void *param)
{
    (void)param;

    while (1) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(BLE_ADV_WATCHDOG_INTERVAL_MS));
        vTaskDelay(pdMS_TO_TICKS(BLE_ADV_RETRY_DELAY_MS));
        ble_start_advertising();
    }
}

bool hal_ble_init(hal_ble_rx_callback_t rx_callback)
{
    if (rx_callback == NULL) return false;
    
    g_rx_callback = rx_callback;
    g_ble_mutex = xSemaphoreCreateMutex();
    if (g_ble_mutex == NULL) return false;

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));
        return false;
    }

    err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE init failed: %s", esp_err_to_name(err));
        return false;
    }

    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_hs_cfg.reset_cb = ble_on_reset;

    ble_svc_gap_init();
    ble_svc_gap_device_name_set(g_device_name);
    ble_svc_gatt_init();
    ble_gatts_count_cfg(g_ble_gatt_svcs);
    ble_gatts_add_svcs(g_ble_gatt_svcs);

    if (g_ble_adv_task_handle == NULL) {
        if (xTaskCreate(ble_advertising_watchdog_task, "ble_adv_wd", 3072, NULL, 4,
                        &g_ble_adv_task_handle) != pdPASS) {
            ESP_LOGE(TAG, "Failed to create BLE advertising watchdog task");
            return false;
        }
    }

    nimble_port_freertos_init(ble_host_task);

    ESP_LOGI(TAG, "✅ BLE init succeeded");
    return true;
}

bool hal_ble_send(const uint8_t *data, uint16_t len)
{
    if (data == NULL || len == 0) return false;

    xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
    if (g_ble_state != HAL_BLE_CONNECTED || g_ble_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        g_ble_tx_fail++;
        xSemaphoreGive(g_ble_mutex);
        return false;
    }
    uint16_t conn_handle = g_ble_conn_handle;
    xSemaphoreGive(g_ble_mutex);

    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
    if (om == NULL) {
        g_ble_tx_fail++;
        return false;
    }

    int rc = ble_gatts_notify_custom(conn_handle, g_ble_tx_chr_val_handle, om);
    if (rc == 0) {
        g_ble_tx_ok++;
    } else {
        g_ble_tx_fail++;
    }
    return (rc == 0);
}

hal_ble_state_t hal_ble_get_state(void)
{
    hal_ble_state_t state;
    xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
    state = g_ble_state;
    xSemaphoreGive(g_ble_mutex);
    return state;
}

void hal_ble_disconnect(void)
{
    xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
    if (g_ble_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(g_ble_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    }
    xSemaphoreGive(g_ble_mutex);
}

bool hal_ble_set_device_name(const char *name)
{
    if (name == NULL || strlen(name) > 31) return false;
    strncpy(g_device_name, name, sizeof(g_device_name) - 1);
    g_device_name[sizeof(g_device_name) - 1] = '\0';
    ble_svc_gap_device_name_set(g_device_name);
    if (g_ble_host_synced && ble_gap_adv_active()) {
        ble_gap_adv_stop();
        ble_request_advertising_restart();
    }
    return true;
}

void hal_ble_log_status(void)
{
    xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
    hal_ble_state_t state = g_ble_state;
    uint16_t conn = g_ble_conn_handle;
    xSemaphoreGive(g_ble_mutex);

    const char *state_str = (state == HAL_BLE_CONNECTED)   ? "CONNECTED"
                          : (state == HAL_BLE_ADVERTISING) ? "ADVERTISING"
                                                           : "DISCONNECTED";

    bool adv_active = g_ble_host_synced ? ble_gap_adv_active() : false;

    char addr_str[18] = "??:??:??:??:??:??";
    if (g_ble_own_addr_valid) {
        snprintf(addr_str, sizeof(addr_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                 g_ble_own_addr[5], g_ble_own_addr[4], g_ble_own_addr[3],
                 g_ble_own_addr[2], g_ble_own_addr[1], g_ble_own_addr[0]);
    }

    ESP_LOGI(TAG, "[BLE] name=\"%s\" state=%s synced=%d adv_active=%d addr=%s conn_handle=%u",
             g_device_name, state_str, g_ble_host_synced, adv_active, addr_str,
             (state == HAL_BLE_CONNECTED) ? conn : 0xFFFF);
    ESP_LOGI(TAG, "[BLE] conns=%lu conn_fail=%lu disc=%lu last_reason=%d | rx_bytes=%lu tx_ok=%lu tx_fail=%lu",
             (unsigned long)g_ble_connect_count, (unsigned long)g_ble_conn_fail_count,
             (unsigned long)g_ble_disconnect_count, g_ble_last_disc_reason,
             (unsigned long)g_ble_rx_bytes, (unsigned long)g_ble_tx_ok,
             (unsigned long)g_ble_tx_fail);

    /* Actionable hints for the two failure shapes we care about. */
    if (!g_ble_host_synced) {
        ESP_LOGW(TAG, "[BLE] host not synced yet -- stack still starting, or it reset (see earlier log)");
    } else if (!adv_active && state != HAL_BLE_CONNECTED) {
        ESP_LOGW(TAG, "[BLE] not advertising and not connected -- device is invisible to scanners");
    } else if (state != HAL_BLE_CONNECTED && g_ble_connect_count == 0) {
        ESP_LOGW(TAG, "[BLE] advertising as \"%s\" but never connected -- check the scanner's name filter, "
                      "range, and that BT is on", g_device_name);
    }
}

bool hal_ble_get_peer_addr(uint8_t *mac_addr)
{
    if (mac_addr == NULL) return false;
    xSemaphoreTake(g_ble_mutex, portMAX_DELAY);
    if (g_ble_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        xSemaphoreGive(g_ble_mutex);
        return false;
    }
    struct ble_gap_conn_desc desc;
    int rc = ble_gap_conn_find(g_ble_conn_handle, &desc);
    xSemaphoreGive(g_ble_mutex);
    if (rc != 0) return false;
    memcpy(mac_addr, desc.peer_id_addr.val, 6);
    return true;
}
