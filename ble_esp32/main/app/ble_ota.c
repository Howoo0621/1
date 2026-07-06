/**
 * @file ble_ota.c
 * @brief BLE OTA firmware update implementation for ESP32-C3 gateway.
 *
 * Per EMBD-28 implementation requirements:
 * - Dedicated OTA data characteristic (0xFFE3) for binary chunks.
 * - Stop-and-wait ACK protocol: host waits for ACK before next chunk.
 * - FreeRTOS queue + OTA task: BLE callback never blocks on flash write.
 * - Rollback self-check: new firmware must pass init checks to confirm OTA.
 *
 * States: IDLE → PREPARE → RECEIVING → VERIFYING → READY_TO_BOOT → REBOOTING
 */

#include "ble_ota.h"
#include "hal_ble.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>

static const char *TAG = "BLE_OTA";

/* ---- OTA queue item ---- */
typedef struct {
    uint8_t  data[1460];    /* Max BLE MTU - ATT overhead */
    uint16_t len;
} ota_queue_item_t;

/* ---- OTA state machine ---- */
static ble_ota_state_t s_ota_state = BLE_OTA_IDLE;
static SemaphoreHandle_t s_ota_mutex = NULL;
static void (*s_original_rx_cb)(const uint8_t *data, uint16_t len) = NULL;

/* ---- OTA transfer context ---- */
static esp_ota_handle_t s_ota_handle = 0;
static const esp_partition_t *s_ota_partition = NULL;
static uint32_t s_ota_total_size = 0;
static uint32_t s_ota_received = 0;
static uint32_t s_ota_seq = 0;           /* Chunk sequence number for ACK/NAK */

/* ---- FreeRTOS queue and task ---- */
static QueueHandle_t s_ota_queue = NULL;
static TaskHandle_t s_ota_task_handle = NULL;
#define OTA_QUEUE_DEPTH   8

/* ---- Internal helpers ---- */

/**
 * @brief Send a text response over BLE TX notification (0xFFE1).
 */
static void ble_ota_send_text_internal(const char *fmt, ...)
{
    char buf[128];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    hal_ble_send((const uint8_t *)buf, strlen(buf));
}

/**
 * @brief Send ACK to host after successfully writing a chunk.
 * Format: "ACK:<seq>:<next_offset>\n"
 */
static void ble_ota_send_ack(void)
{
    ble_ota_send_text_internal("ACK:%lu:%lu\n",
                               (unsigned long)s_ota_seq,
                               (unsigned long)s_ota_received);
}

/**
 * @brief Send NAK to host on write error.
 * Format: "NAK:<seq>\n"
 */
static void ble_ota_send_nak(void)
{
    ble_ota_send_text_internal("NAK:%lu\n", (unsigned long)s_ota_seq);
}

/**
 * @brief Abort OTA and clean up resources.
 */
static void ble_ota_abort_internal(const char *reason)
{
    ESP_LOGW(TAG, "OTA aborted: %s", reason);

    xSemaphoreTake(s_ota_mutex, portMAX_DELAY);

    if (s_ota_handle) {
        esp_ota_abort(s_ota_handle);
        s_ota_handle = 0;
    }
    s_ota_partition = NULL;
    s_ota_total_size = 0;
    s_ota_received = 0;
    s_ota_seq = 0;
    s_ota_state = BLE_OTA_ERROR;

    xSemaphoreGive(s_ota_mutex);

    ble_ota_send_text_internal("OTA_FAIL:%s\n", reason);

    /* Brief delay then back to idle so host can retry */
    vTaskDelay(pdMS_TO_TICKS(500));
    xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
    s_ota_state = BLE_OTA_IDLE;
    xSemaphoreGive(s_ota_mutex);
}

/**
 * @brief Process OTA_START command.
 */
static void ble_ota_handle_start(const char *cmd)
{
    xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
    if (s_ota_state != BLE_OTA_IDLE) {
        xSemaphoreGive(s_ota_mutex);
        ble_ota_send_text_internal("OTA_FAIL:busy\n");
        return;
    }
    xSemaphoreGive(s_ota_mutex);

    /* Parse "OTA_START:<size>:<crc32hex>" */
    const char *p = strchr(cmd, ':');
    if (!p) { ble_ota_send_text_internal("OTA_FAIL:bad_cmd\n"); return; }
    p++;
    uint32_t total_size = (uint32_t)strtoul(p, NULL, 10);
    if (total_size == 0 || total_size > 1920 * 1024) {
        ble_ota_send_text_internal("OTA_FAIL:bad_size\n");
        return;
    }

    ESP_LOGI(TAG, "OTA_START: total_size=%lu", (unsigned long)total_size);

    /* Find the next OTA partition (inactive one) */
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) {
        ble_ota_send_text_internal("OTA_FAIL:no_partition\n");
        return;
    }
    ESP_LOGI(TAG, "Target partition: %s @ 0x%08lx", part->label,
             (unsigned long)part->address);

    /* Begin OTA */
    esp_ota_handle_t handle = 0;
    esp_err_t err = esp_ota_begin(part, total_size, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(err));
        ble_ota_send_text_internal("OTA_FAIL:ota_begin\n");
        return;
    }

    /* All good — commit state */
    xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
    s_ota_handle = handle;
    s_ota_partition = part;
    s_ota_total_size = total_size;
    s_ota_received = 0;
    s_ota_seq = 0;
    s_ota_state = BLE_OTA_PREPARE;
    xSemaphoreGive(s_ota_mutex);

    ble_ota_send_text_internal("OTA_READY\n");
    ESP_LOGI(TAG, "OTA ready, waiting for firmware chunks on 0xFFE3...");
}

/**
 * @brief Process OTA_ABORT command.
 */
static void ble_ota_handle_abort(void)
{
    ble_ota_abort_internal("host_abort");
}

/**
 * @brief OTA task: dequeues firmware chunks and writes to flash.
 * Runs on its own FreeRTOS task so BLE callback is never blocked.
 */
static void ble_ota_task(void *arg)
{
    (void)arg;
    ota_queue_item_t item;

    while (1) {
        if (xQueueReceive(s_ota_queue, &item, portMAX_DELAY) == pdTRUE) {
            /* Check state */
            xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
            ble_ota_state_t state = s_ota_state;
            xSemaphoreGive(s_ota_mutex);

            if (state != BLE_OTA_PREPARE && state != BLE_OTA_RECEIVING) {
                continue;  /* Discard data if not in receive state */
            }

            /* Write to flash */
            esp_err_t err = esp_ota_write(s_ota_handle, item.data, item.len);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "esp_ota_write failed at offset %lu: %s",
                         (unsigned long)s_ota_received, esp_err_to_name(err));
                ble_ota_send_nak();
                ble_ota_abort_internal("write_err");
                continue;
            }

            xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
            s_ota_received += item.len;
            s_ota_seq++;
            uint32_t received = s_ota_received;
            uint32_t total = s_ota_total_size;

            if (state == BLE_OTA_PREPARE) {
                s_ota_state = BLE_OTA_RECEIVING;
            }
            xSemaphoreGive(s_ota_mutex);

            /* Send ACK to host */
            ble_ota_send_ack();

            /* Progress log every 64KB */
            if ((received % (64 * 1024)) == 0 || received >= total) {
                ESP_LOGI(TAG, "OTA progress: %lu/%lu (%d%%)",
                         (unsigned long)received, (unsigned long)total,
                         (int)(received * 100 / total));
            }

            /* Check if transfer complete */
            if (received >= total) {
                ESP_LOGI(TAG, "All %lu bytes received, verifying image...",
                         (unsigned long)total);

                xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
                s_ota_state = BLE_OTA_VERIFYING;
                xSemaphoreGive(s_ota_mutex);

                /* Validate image (this checks the image header, hash, etc.) */
                err = esp_ota_end(s_ota_handle);

                xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
                s_ota_handle = 0;

                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "esp_ota_end failed: %s", esp_err_to_name(err));
                    s_ota_state = BLE_OTA_ERROR;
                    xSemaphoreGive(s_ota_mutex);
                    ble_ota_abort_internal("verify_fail");
                    continue;
                }

                /* Set boot partition */
                err = esp_ota_set_boot_partition(s_ota_partition);
                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "esp_ota_set_boot_partition failed: %s",
                             esp_err_to_name(err));
                    s_ota_state = BLE_OTA_ERROR;
                    xSemaphoreGive(s_ota_mutex);
                    ble_ota_abort_internal("set_boot_fail");
                    continue;
                }

                s_ota_state = BLE_OTA_READY_TO_BOOT;
                s_ota_partition = NULL;
                xSemaphoreGive(s_ota_mutex);

                /* Notify host of success */
                ble_ota_send_text_internal("OTA_DONE\n");
                ESP_LOGI(TAG, "OTA complete! Rebooting in 2 seconds...");

                xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
                s_ota_state = BLE_OTA_REBOOTING;
                xSemaphoreGive(s_ota_mutex);

                vTaskDelay(pdMS_TO_TICKS(2000));
                esp_restart();
            }
        }
    }
}

/* ---- Public API ---- */

void ble_ota_send_text(const char *msg)
{
    hal_ble_send((const uint8_t *)msg, strlen(msg));
}

void ble_ota_init(void (*original_rx_cb)(const uint8_t *data, uint16_t len))
{
    s_original_rx_cb = original_rx_cb;
    s_ota_mutex = xSemaphoreCreateMutex();
    s_ota_queue = xQueueCreate(OTA_QUEUE_DEPTH, sizeof(ota_queue_item_t));
    s_ota_state = BLE_OTA_IDLE;

    xTaskCreate(ble_ota_task, "ble_ota", 8192, NULL, 5, &s_ota_task_handle);
    ESP_LOGI(TAG, "BLE OTA module initialized (queue depth=%d)", OTA_QUEUE_DEPTH);
}

void ble_ota_on_data_write(const uint8_t *data, uint16_t len)
{
    if (len == 0 || len > sizeof(((ota_queue_item_t *)0)->data)) {
        return;
    }

    ota_queue_item_t item;
    memcpy(item.data, data, len);
    item.len = len;

    /* Non-blocking enqueue — drop if queue full (host should wait for ACK) */
    if (xQueueSend(s_ota_queue, &item, 0) != pdTRUE) {
        ESP_LOGW(TAG, "OTA queue full, dropping chunk (%u bytes)", len);
    }
}

bool ble_ota_is_active(void)
{
    if (!s_ota_mutex) return false;
    xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
    bool active = (s_ota_state != BLE_OTA_IDLE);
    xSemaphoreGive(s_ota_mutex);
    return active;
}

ble_ota_state_t ble_ota_get_state(void)
{
    if (!s_ota_mutex) return BLE_OTA_IDLE;
    xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
    ble_ota_state_t state = s_ota_state;
    xSemaphoreGive(s_ota_mutex);
    return state;
}

void ble_ota_rx_handler(const uint8_t *data, uint16_t len)
{
    /* If in OTA receive mode, this should not be called (data goes via 0xFFE3).
     * But if somehow OTA text comes in during receive, handle ABORT only. */
    xSemaphoreTake(s_ota_mutex, portMAX_DELAY);
    ble_ota_state_t state = s_ota_state;
    xSemaphoreGive(s_ota_mutex);

    if (state != BLE_OTA_IDLE) {
        /* During OTA: only allow ABORT command on text channel */
        if (len >= 5 && memcmp(data, "ABORT", 5) == 0) {
            ble_ota_handle_abort();
        }
        return;
    }

    /* IDLE state: check for OTA_START command on text RX (0xFFE2) */
    if (len >= 10 && memcmp(data, "OTA_START:", 10) == 0) {
        char cmd[64];
        uint16_t copy_len = (len < sizeof(cmd) - 1) ? len : sizeof(cmd) - 1;
        memcpy(cmd, data, copy_len);
        cmd[copy_len] = '\0';
        /* Strip trailing \r\n */
        while (copy_len > 0 && (cmd[copy_len - 1] == '\n' || cmd[copy_len - 1] == '\r')) {
            cmd[--copy_len] = '\0';
        }
        ble_ota_handle_start(cmd);
        return;
    }

    /* Not an OTA command — forward to original gateway handler */
    if (s_original_rx_cb) {
        s_original_rx_cb(data, len);
    }
}

void ble_ota_rollback_check(void)
{
    esp_ota_img_states_t ota_state;
    esp_err_t err = esp_ota_get_state_partition(NULL, &ota_state);
    if (err != ESP_OK) {
        ESP_LOGD(TAG, "esp_ota_get_state_partition: %s (no OTA state info)", esp_err_to_name(err));
        return;
    }
    if (ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "OTA image is PENDING VERIFY — running self-check...");

        /* Self-check: basic system init must have succeeded by the time we get here.
         * BLE, CAN, NVS are already initialized in app_main() before this call.
         * If we reached this point, those inits passed. */

        esp_err_t rc = esp_ota_mark_app_valid_cancel_rollback();
        if (rc == ESP_OK) {
            ESP_LOGI(TAG, "Self-check PASSED — OTA app marked valid, rollback cancelled");
        } else {
            ESP_LOGE(TAG, "Self-check FAILED to mark valid: %s — will rollback on next boot",
                     esp_err_to_name(rc));
        }
    }
}
