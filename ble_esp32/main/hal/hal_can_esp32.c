#include "hal_can.h"
#include "board_config.h"

#include "driver/twai.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <inttypes.h>

static const char *TAG = "HAL_CAN";

/*
 * Lightweight traffic counters for debugging "no CAN communication".
 *
 * The TWAI state / error counters tell you whether the controller is healthy,
 * but not whether traffic is actually flowing. These answer the practical
 * questions:
 *   - tx_ok climbing, rx == 0           -> we transmit, nobody answers
 *     (slave unpowered/unwired, wrong baud, bus not terminated, TX/RX swapped)
 *   - tx_fail climbing                  -> no ACK on the bus at all
 *     (only node on the bus, or transceiver/wiring fault)
 *   - everything 0                      -> we are not even trying to send
 */
static uint32_t s_tx_ok        = 0;
static uint32_t s_tx_fail      = 0;
static uint32_t s_rx_count     = 0;
static int64_t  s_last_rx_us   = -1;   /* esp_timer time of last RX; -1 = never */
static int64_t  s_last_tx_us   = -1;   /* esp_timer time of last successful TX; -1 = never */

/**
 * @brief Initialize the CAN/TWAI driver and start the controller.
 *
 * A failure here is logged and tolerated rather than aborting the whole
 * application: BLE/UART remain the primary host links and must still come up
 * even if the CAN peripheral cannot be brought online (e.g. transceiver not
 * populated on a bench board).
 *
 * @param None.
 * @return None.
 */
void hal_can_init(void)
{
    /** TWAI general configuration, including TX/RX pins, operating mode, and queue lengths. */
    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(
        CAN_TX_PIN, CAN_RX_PIN, TWAI_MODE_NORMAL);
    g_config.rx_queue_len = CAN_RX_QUEUE_LEN;
    g_config.tx_queue_len = CAN_TX_QUEUE_LEN;

    /** TWAI bit-timing configuration; the current bus rate is 50 kbit/s. */
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_50KBITS();

    /** TWAI acceptance-filter configuration; currently accepts CAN frames of all IDs. */
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    esp_err_t err = twai_driver_install(&g_config, &t_config, &f_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "twai_driver_install failed: %s (CAN disabled)", esp_err_to_name(err));
        return;
    }
    err = twai_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "twai_start failed: %s (CAN disabled)", esp_err_to_name(err));
        twai_driver_uninstall();
    }
}

/**
 * @brief Transmit one standard CAN data frame.
 *
 * @param id CAN frame identifier; this project uses a standard-frame ID to denote the target or source node.
 * @param data Pointer to the buffer with the data to send; at most the first 8 bytes are sent.
 * @param len Length of the data to send, in bytes; values greater than 8 are truncated to 8.
 * @param timeout_ms Transmit-wait timeout, in milliseconds.
 * @return true on successful transmission; false on timeout or driver error.
 */
bool hal_can_send(uint32_t id, const uint8_t *data, uint8_t len, uint32_t timeout_ms)
{
    /** TWAI transmit message struct, carrying the ID, data length, and up to 8 data bytes. */
    twai_message_t msg = {0};
    msg.extd              = 0;
    msg.rtr               = 0;
    msg.identifier        = id;
    msg.data_length_code  = (len > 8) ? 8 : len;
    for (int i = 0; i < msg.data_length_code; i++)
        msg.data[i] = data[i];

    bool ok = twai_transmit(&msg, pdMS_TO_TICKS(timeout_ms)) == ESP_OK;
    if (ok) {
        s_tx_ok++;
        s_last_tx_us = esp_timer_get_time();
    } else {
        s_tx_fail++;
    }

    /* Per-frame trace (off unless the HAL_CAN log level is raised to DEBUG).
     * Lets you confirm exactly what is going onto the wire when chasing a
     * silent bus, without flooding the console during normal operation. */
    ESP_LOGD(TAG, "TX %s id=0x%03" PRIx32 " dlc=%u [%02x %02x %02x %02x %02x %02x %02x %02x]",
             ok ? "ok " : "ERR", id, msg.data_length_code,
             msg.data[0], msg.data[1], msg.data[2], msg.data[3],
             msg.data[4], msg.data[5], msg.data[6], msg.data[7]);

    return ok;
}

/**
 * @brief Receive one CAN data frame.
 *
 * @param id Output parameter; on success, the CAN frame identifier is written here.
 * @param data Output parameter; on success, the frame data is written here. The caller must provide at least 8 bytes of space.
 * @param len Output parameter; on success, the valid data length is written here, in bytes.
 * @param timeout_ms Receive-wait timeout, in milliseconds; 0 means a non-blocking poll.
 * @return true if a valid frame was received; false on timeout or driver error.
 */
bool hal_can_receive(uint32_t *id, uint8_t *data, uint8_t *len, uint32_t timeout_ms)
{
    /** TWAI receive message struct, used to hold the CAN frame read by the driver. */
    twai_message_t msg;
    if (twai_receive(&msg, pdMS_TO_TICKS(timeout_ms)) != ESP_OK)
        return false;

    *id  = msg.identifier;
    *len = msg.data_length_code;
    for (int i = 0; i < msg.data_length_code; i++)
        data[i] = msg.data[i];

    s_rx_count++;
    s_last_rx_us = esp_timer_get_time();

    ESP_LOGD(TAG, "RX     id=0x%03" PRIx32 " dlc=%u [%02x %02x %02x %02x %02x %02x %02x %02x]",
             msg.identifier, msg.data_length_code,
             msg.data[0], msg.data[1], msg.data[2], msg.data[3],
             msg.data[4], msg.data[5], msg.data[6], msg.data[7]);

    return true;
}

/**
 * @brief Get the current CAN/TWAI controller state.
 *
 * @param None.
 * @return hal_can_state_t current controller state; returns HAL_CAN_STATE_UNKNOWN if the query fails.
 */
hal_can_state_t hal_can_get_state(void)
{
    /** TWAI driver status info, including bus state, error counters, queue status, etc. */
    twai_status_info_t info;
    if (twai_get_status_info(&info) != ESP_OK)
        return HAL_CAN_STATE_UNKNOWN;

    switch (info.state) {
    case TWAI_STATE_BUS_OFF: return HAL_CAN_STATE_BUS_OFF;
    case TWAI_STATE_STOPPED: return HAL_CAN_STATE_STOPPED;
    case TWAI_STATE_RUNNING: return HAL_CAN_STATE_RUNNING;
    default:                 return HAL_CAN_STATE_UNKNOWN;
    }
}

/**
 * @brief Initiate the CAN bus-off recovery procedure.
 *
 * @param None.
 * @return None.
 */
void hal_can_recover(void)
{
    twai_initiate_recovery();
}

/**
 * @brief Restart a stopped CAN/TWAI controller.
 *
 * @param None.
 * @return None.
 */
void hal_can_restart(void)
{
    twai_start();
}

/**
 * @brief Get the CAN error counters
 *
 * @param tec Output parameter, transmit error counter
 * @param rec Output parameter, receive error counter
 * @return true on success, false on failure
 */
bool hal_can_get_error_counters(uint8_t *tec, uint8_t *rec)
{
    twai_status_info_t info;
    if (twai_get_status_info(&info) != ESP_OK) {
        return false;
    }
    *tec = info.tx_error_counter;
    *rec = info.rx_error_counter;
    return true;
}

/**
 * @brief Get CAN traffic counters (frames transmitted/received since boot).
 *
 * Complements hal_can_get_error_counters(): the error counters describe bus
 * health, these describe whether traffic is actually flowing.
 *
 * @param tx_ok   Output, count of successfully transmitted frames (NULL to skip).
 * @param tx_fail Output, count of failed transmits (timeout / no ACK) (NULL to skip).
 * @param rx      Output, count of received frames (NULL to skip).
 * @return None.
 */
void hal_can_get_traffic_counters(uint32_t *tx_ok, uint32_t *tx_fail, uint32_t *rx)
{
    if (tx_ok)   *tx_ok   = s_tx_ok;
    if (tx_fail) *tx_fail = s_tx_fail;
    if (rx)      *rx      = s_rx_count;
}

/**
 * @brief Print a comprehensive one-line CAN status to the serial console.
 *
 * Combines controller state, hardware error counters (TEC/REC) and software
 * traffic counters (tx/rx + age of last frame) so a single line answers
 * "why is there no CAN communication?". Intended to be called periodically
 * from the diagnostics task.
 *
 * @param None.
 * @return None.
 */
void hal_can_log_status(void)
{
    twai_status_info_t info;
    bool have_info = (twai_get_status_info(&info) == ESP_OK);

    const char *state_str = "UNKNOWN";
    if (have_info) {
        switch (info.state) {
        case TWAI_STATE_RUNNING:  state_str = "RUNNING";  break;
        case TWAI_STATE_BUS_OFF:  state_str = "BUS_OFF";  break;
        case TWAI_STATE_STOPPED:  state_str = "STOPPED";  break;
        default:                  state_str = "RECOVERING"; break;
        }
    }

    int64_t now = esp_timer_get_time();

    char rx_age[24];
    if (s_last_rx_us < 0) {
        snprintf(rx_age, sizeof(rx_age), "never");
    } else {
        snprintf(rx_age, sizeof(rx_age), "%lldms_ago",
                 (long long)((now - s_last_rx_us) / 1000));
    }

    char tx_age[24];
    if (s_last_tx_us < 0) {
        snprintf(tx_age, sizeof(tx_age), "never");
    } else {
        snprintf(tx_age, sizeof(tx_age), "%lldms_ago",
                 (long long)((now - s_last_tx_us) / 1000));
    }

    if (have_info) {
        ESP_LOGI(TAG,
                 "[CAN] state=%s TEC=%u REC=%u | tx_ok=%" PRIu32 " tx_fail=%" PRIu32
                 " last_tx=%s | rx=%" PRIu32 " last_rx=%s | msgs_to_rx=%" PRIu32,
                 state_str, info.tx_error_counter, info.rx_error_counter,
                 s_tx_ok, s_tx_fail, tx_age, s_rx_count, rx_age,
                 info.msgs_to_rx);
    } else {
        ESP_LOGI(TAG,
                 "[CAN] state=%s (status unavailable) | tx_ok=%" PRIu32 " tx_fail=%" PRIu32
                 " last_tx=%s | rx=%" PRIu32 " last_rx=%s",
                 state_str, s_tx_ok, s_tx_fail, tx_age, s_rx_count, rx_age);
    }

    /* Actionable hint when the bus looks one-sided. Rate is bounded by the
     * caller (diagnostics task, ~1 Hz), so this will not flood the log. */
    if (s_tx_ok > 0 && s_rx_count == 0) {
        ESP_LOGW(TAG, "[CAN] transmitting but no frames received -- check slave power, "
                      "wiring, 50k baud match, and 120R termination");
    } else if (s_tx_fail > 0 && s_tx_ok == 0) {
        ESP_LOGW(TAG, "[CAN] every transmit failed (no ACK) -- is any other node on the bus?");
    }
}
