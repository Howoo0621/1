/**
 * @file hal_can.h
 * @brief CAN 通信驱动硬件抽象层接口
 *
 * 提供 CAN 总线收发的统一接口。协议帧编解码在 APP 层实现，
 * 本层仅负责底层硬件的初始化、发送、接收和错误恢复。
 */

#ifndef HAL_CAN_H
#define HAL_CAN_H

#include <stdint.h>
#include <stdbool.h>

/** @brief CAN 消息结构体（平台无关） */
typedef struct {
    uint32_t id;        /**< CAN 帧 ID（标准帧 11 位） */
    uint8_t  data[8];   /**< 数据域，最多 8 字节 */
    uint8_t  dlc;       /**< 数据长度码 (Data Length Code)，0~8 */
    bool     is_extended; /**< true=扩展帧(29位ID), false=标准帧(11位ID) */
    bool     is_rtr;      /**< true=远程帧, false=数据帧 */
} hal_can_msg_t;

/** @brief CAN 总线状态 */
typedef enum {
    HAL_CAN_STATE_RUNNING,    /**< 正常运行 */
    HAL_CAN_STATE_BUS_OFF,    /**< 总线关闭（严重错误） */
    HAL_CAN_STATE_STOPPED,    /**< 已停止 */
    HAL_CAN_STATE_ERROR,      /**< 其他错误 */
} hal_can_state_t;

/**
 * @brief 初始化 CAN 硬件
 *
 * 配置 CAN 控制器引脚、波特率、过滤器及收发队列后启动总线。
 *
 * @param tx_pin  CAN TX 引脚号
 * @param rx_pin  CAN RX 引脚号
 * @return  0 成功, 负值表示失败
 */
int hal_can_init(int tx_pin, int rx_pin);

/**
 * @brief 发送一帧 CAN 消息
 *
 * @param msg         指向待发送消息结构体的指针
 * @param timeout_ms  发送超时时间（毫秒），0 表示不等待
 * @return  0 成功, 负值表示失败或超时
 */
int hal_can_transmit(const hal_can_msg_t *msg, uint32_t timeout_ms);

/**
 * @brief 尝试接收一帧 CAN 消息（非阻塞）
 *
 * 从接收队列中取出一帧消息。如果队列为空则立即返回失败。
 *
 * @param msg  指向接收缓冲区的指针，成功时填充消息内容
 * @return  0 表示成功接收到一帧, 负值表示队列为空或错误
 */
int hal_can_receive(hal_can_msg_t *msg);

/**
 * @brief 获取 CAN 总线当前状态
 *
 * @return  CAN 总线状态枚举值
 */
hal_can_state_t hal_can_get_state(void);

/**
 * @brief 发起 CAN 总线恢复
 *
 * 当总线进入 Bus-Off 状态时调用，触发硬件恢复流程。
 *
 * @return  0 成功发起恢复, 负值表示失败
 */
int hal_can_recover(void);

/**
 * @brief 重新启动 CAN 总线
 *
 * 恢复完成后（状态为 STOPPED 时）调用，重新挂载到总线。
 *
 * @return  0 成功, 负值表示失败
 */
int hal_can_start(void);

/**
 * @brief 获取 CAN 错误计数器
 *
 * 读取发送错误计数器(TEC)和接收错误计数器(REC)，用于监控总线健康状态。
 * TEC/REC > 127 表示 Error-Passive 状态，> 255 表示 Bus-Off。
 *
 * @param tec  输出参数，发送错误计数器
 * @param rec  输出参数，接收错误计数器
 * @return  0 成功, 负值表示失败
 */
int hal_can_get_error_counters(uint8_t *tec, uint8_t *rec);

#endif /* HAL_CAN_H */
