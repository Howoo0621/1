/**
 * @file hal_can_esp32.c
 * @brief ESP32 TWAI (CAN) 驱动实现
 *
 * 使用 ESP32 TWAI 驱动实现 CAN 总线通信，
 * 波特率 50Kbps，接收队列扩大到 50 帧以防并发丢包。
 */

#include "hal/hal_can.h"
#include "driver/twai.h"
#include "esp_log.h"

static const char *TAG = "HAL_CAN";

/** @brief 接收队列长度，加大以防止高负载下丢帧 */
#define CAN_RX_QUEUE_LEN  50

/** @brief 发送队列长度 */
#define CAN_TX_QUEUE_LEN  20

int hal_can_init(int tx_pin, int rx_pin)
{
    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(tx_pin, rx_pin, TWAI_MODE_NORMAL);
    g_config.rx_queue_len = CAN_RX_QUEUE_LEN;
    g_config.tx_queue_len = CAN_TX_QUEUE_LEN;

    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_50KBITS();
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&g_config, &t_config, &f_config) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to install TWAI driver");
        return -1;
    }
    if (twai_start() != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start TWAI");
        return -2;
    }

    ESP_LOGI(TAG, "TWAI initialized: tx=%d, rx=%d, 50Kbps", tx_pin, rx_pin);
    return 0;
}

int hal_can_transmit(const hal_can_msg_t *msg, uint32_t timeout_ms)
{
    twai_message_t tx_msg = {
        .extd               = msg->is_extended ? 1 : 0,
        .rtr                = msg->is_rtr ? 1 : 0,
        .identifier         = msg->id,
        .data_length_code   = msg->dlc,
    };
    for (int i = 0; i < msg->dlc && i < 8; i++) {
        tx_msg.data[i] = msg->data[i];
    }

    if (twai_transmit(&tx_msg, pdMS_TO_TICKS(timeout_ms)) != ESP_OK) {
        return -1;
    }
    return 0;
}

int hal_can_receive(hal_can_msg_t *msg)
{
    twai_message_t rx_msg;
    if (twai_receive(&rx_msg, 0) != ESP_OK) {
        return -1;
    }

    msg->id          = rx_msg.identifier;
    msg->dlc         = rx_msg.data_length_code;
    msg->is_extended = rx_msg.extd ? true : false;
    msg->is_rtr      = rx_msg.rtr ? true : false;
    for (int i = 0; i < rx_msg.data_length_code && i < 8; i++) {
        msg->data[i] = rx_msg.data[i];
    }
    return 0;
}

hal_can_state_t hal_can_get_state(void)
{
    twai_status_info_t info;
    if (twai_get_status_info(&info) != ESP_OK) {
        return HAL_CAN_STATE_ERROR;
    }
    switch (info.state) {
        case TWAI_STATE_BUS_OFF: return HAL_CAN_STATE_BUS_OFF;
        case TWAI_STATE_STOPPED: return HAL_CAN_STATE_STOPPED;
        case TWAI_STATE_RUNNING: return HAL_CAN_STATE_RUNNING;
        default:                 return HAL_CAN_STATE_ERROR;
    }
}

int hal_can_recover(void)
{
    return (twai_initiate_recovery() == ESP_OK) ? 0 : -1;
}

int hal_can_start(void)
{
    return (twai_start() == ESP_OK) ? 0 : -1;
}

int hal_can_get_error_counters(uint8_t *tec, uint8_t *rec)
{
    twai_status_info_t info;
    if (twai_get_status_info(&info) != ESP_OK) {
        return -1;
    }
    *tec = info.tx_error_counter;
    *rec = info.rx_error_counter;
    return 0;
}
