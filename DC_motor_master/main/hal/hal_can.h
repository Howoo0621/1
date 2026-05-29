#pragma once

#include <stdint.h>
#include <stdbool.h>

/*
 * CAN 总线硬件抽象层接口。
 * 封装 ESP32 TWAI 驱动细节，为上层提供 CAN 帧收发、状态查询和故障恢复能力。
 */

/**
 * @brief CAN/TWAI 控制器运行状态。
 */
typedef enum {
    /** @brief CAN 控制器正在运行，可正常收发帧。 */
    HAL_CAN_STATE_RUNNING,

    /** @brief CAN 总线关闭状态，通常由严重总线错误触发，需要恢复。 */
    HAL_CAN_STATE_BUS_OFF,

    /** @brief CAN 控制器已停止，需要重新启动后才能收发帧。 */
    HAL_CAN_STATE_STOPPED,

    /** @brief 无法识别或查询失败的未知状态。 */
    HAL_CAN_STATE_UNKNOWN
} hal_can_state_t;

/**
 * @brief 初始化 CAN/TWAI 驱动并启动控制器。
 *
 * @param 无。
 * @return 无。
 */
void hal_can_init(void);

/**
 * @brief 发送一帧标准 CAN 数据帧。
 *
 * @param id CAN 帧标识符，当前工程使用标准帧 ID 表示目标或源节点。
 * @param data 待发送数据缓冲区指针，最多发送前 8 字节。
 * @param len 待发送数据长度，单位字节；大于 8 时会被截断为 8。
 * @param timeout_ms 发送等待超时时间，单位毫秒。
 * @return true 发送成功；false 发送超时或驱动返回错误。
 */
bool hal_can_send(uint32_t id, const uint8_t *data, uint8_t len, uint32_t timeout_ms);

/**
 * @brief 接收一帧 CAN 数据帧。
 *
 * @param id 输出参数，接收成功时写入 CAN 帧标识符。
 * @param data 输出参数，接收成功时写入帧数据，调用者需保证至少 8 字节空间。
 * @param len 输出参数，接收成功时写入有效数据长度，单位字节。
 * @param timeout_ms 接收等待超时时间，单位毫秒；为 0 时表示非阻塞查询。
 * @return true 接收到有效帧；false 超时或驱动返回错误。
 */
bool hal_can_receive(uint32_t *id, uint8_t *data, uint8_t *len, uint32_t timeout_ms);

/**
 * @brief 获取当前 CAN/TWAI 控制器状态。
 *
 * @param 无。
 * @return hal_can_state_t 当前控制器状态；查询失败时返回 HAL_CAN_STATE_UNKNOWN。
 */
hal_can_state_t hal_can_get_state(void);

/**
 * @brief 发起 CAN 总线关闭恢复流程。
 *
 * @param 无。
 * @return 无。
 */
void hal_can_recover(void);

/**
 * @brief 重新启动已停止的 CAN/TWAI 控制器。
 *
 * @param 无。
 * @return 无。
 */
void hal_can_restart(void);

/**
 * @brief 获取 CAN 错误计数器
 *
 * 读取发送错误计数器(TEC)和接收错误计数器(REC)，用于监控总线健康状态。
 * TEC/REC > 127 表示 Error-Passive 状态，> 255 表示 Bus-Off。
 *
 * @param tec 输出参数，发送错误计数器
 * @param rec 输出参数，接收错误计数器
 * @return true 成功，false 失败
 */
bool hal_can_get_error_counters(uint8_t *tec, uint8_t *rec);
