#include "hal_can.h"
#include "board_config.h"

#include "driver/twai.h"
#include "esp_err.h"
#include "esp_log.h"

static const char *TAG = "HAL_CAN";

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

    return twai_transmit(&msg, pdMS_TO_TICKS(timeout_ms)) == ESP_OK;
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
