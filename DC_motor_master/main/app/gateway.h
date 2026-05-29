#pragma once

#include <stdint.h>

/*
 * 网关模块。
 * 负责解析上位机 UART 命令、校验动作安全性、下发 CAN 控制帧、处理 CAN 反馈以及广播配置。
 * 实现电机队列调度，确保同一时间只有一个电机在运动。
 */

/**
 * @brief 初始化网关模块内部状态。
 *
 * @param 无。
 * @return 无。
 */
void gateway_init(void);

/**
 * @brief 处理一行来自上位机的命令文本。
 *
 * @param line 以 '\0' 结尾的命令字符串，可为 JSON 动作、CFG 配置或逗号分隔角度命令。
 * @return 无。
 */
void gateway_process_line(const char *line);

/**
 * @brief 轮询并处理 CAN 总线接收到的所有反馈帧。
 *
 * @param 无。
 * @return 无。
 */
void gateway_can_rx_handler(void);

/**
 * @brief 检查 CAN 控制器健康状态，并在停止或总线关闭时尝试恢复。
 *
 * @param 无。
 * @return 无。
 */
void gateway_can_health_check(void);

/**
 * @brief 发送本机电机状态反馈 CAN 帧。
 *
 * @param base_mode 基础模式字段，占用协议低 2 位。
 * @param status_code 状态码字段，占用协议高 3 位。
 * @return 无。
 */
void gateway_send_feedback(uint8_t base_mode, uint8_t status_code);

/**
 * @brief 通过 CAN 广播当前系统配置到所有从节点。
 *
 * @param 无。
 * @return 无。
 */
void gateway_broadcast_config(void);

/**
 * @brief 更新电机队列调度器，检查当前电机状态并启动下一个电机。
 *
 * @param 无。
 * @return 无。
 */
void gateway_update_motor_queue(void);
