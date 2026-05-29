#include "hal_can.h"
#include "board_config.h"

#include "driver/twai.h"
#include "esp_err.h"

/**
 * @brief 初始化 CAN/TWAI 驱动并启动控制器。
 *
 * @param 无。
 * @return 无。
 */
void hal_can_init(void)
{
    /** TWAI 通用配置，包含 TX/RX 引脚、工作模式和队列长度。 */
    twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(
        CAN_TX_PIN, CAN_RX_PIN, TWAI_MODE_NORMAL);
    g_config.rx_queue_len = CAN_RX_QUEUE_LEN;
    g_config.tx_queue_len = CAN_TX_QUEUE_LEN;

    /** TWAI 位时序配置，当前总线速率为 50 kbit/s。 */
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_50KBITS();

    /** TWAI 验收滤波配置，当前接收所有 ID 的 CAN 帧。 */
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    ESP_ERROR_CHECK(twai_driver_install(&g_config, &t_config, &f_config));
    ESP_ERROR_CHECK(twai_start());
}

/**
 * @brief 发送一帧标准 CAN 数据帧。
 *
 * @param id CAN 帧标识符，当前工程使用标准帧 ID 表示目标或源节点。
 * @param data 待发送数据缓冲区指针，最多发送前 8 字节。
 * @param len 待发送数据长度，单位字节；大于 8 时会被截断为 8。
 * @param timeout_ms 发送等待超时时间，单位毫秒。
 * @return true 发送成功；false 发送超时或驱动返回错误。
 */
bool hal_can_send(uint32_t id, const uint8_t *data, uint8_t len, uint32_t timeout_ms)
{
    /** TWAI 发送消息结构体，承载 ID、数据长度和最多 8 字节数据。 */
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
 * @brief 接收一帧 CAN 数据帧。
 *
 * @param id 输出参数，接收成功时写入 CAN 帧标识符。
 * @param data 输出参数，接收成功时写入帧数据，调用者需保证至少 8 字节空间。
 * @param len 输出参数，接收成功时写入有效数据长度，单位字节。
 * @param timeout_ms 接收等待超时时间，单位毫秒；为 0 时表示非阻塞查询。
 * @return true 接收到有效帧；false 超时或驱动返回错误。
 */
bool hal_can_receive(uint32_t *id, uint8_t *data, uint8_t *len, uint32_t timeout_ms)
{
    /** TWAI 接收消息结构体，用于暂存驱动读取到的 CAN 帧。 */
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
 * @brief 获取当前 CAN/TWAI 控制器状态。
 *
 * @param 无。
 * @return hal_can_state_t 当前控制器状态；查询失败时返回 HAL_CAN_STATE_UNKNOWN。
 */
hal_can_state_t hal_can_get_state(void)
{
    /** TWAI 驱动状态信息，包含总线状态、错误计数和队列状态等。 */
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
 * @brief 发起 CAN 总线关闭恢复流程。
 *
 * @param 无。
 * @return 无。
 */
void hal_can_recover(void)
{
    twai_initiate_recovery();
}

/**
 * @brief 重新启动已停止的 CAN/TWAI 控制器。
 *
 * @param 无。
 * @return 无。
 */
void hal_can_restart(void)
{
    twai_start();
}

/**
 * @brief 获取 CAN 错误计数器
 *
 * @param tec 输出参数，发送错误计数器
 * @param rec 输出参数，接收错误计数器
 * @return true 成功，false 失败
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
