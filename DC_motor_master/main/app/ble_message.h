#pragma once

#include <stdint.h>
#include <stddef.h>

/**
 * @file ble_message.h
 * @brief BLE和UART双通道消息发送接口
 * 
 * 提供统一的消息发送接口，自动将消息同时通过UART和BLE发送。
 * 用于替代直接使用printf，确保BLE用户也能看到重要的状态和错误信息。
 */

/**
 * @brief 通过UART和BLE同时发送固定字符串消息
 * 
 * @param msg 要发送的消息字符串（必须以\0结尾）
 */
void ble_message_send(const char *msg);

/**
 * @brief 通过UART和BLE同时发送格式化消息
 * 
 * 支持printf风格的格式化字符串。
 * 
 * @param format 格式化字符串
 * @param ... 可变参数
 * 
 * @note 内部缓冲区大小为256字节，超长消息会被截断
 * 
 * @example
 * ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%d, \"pos\":%.2f}\n", id, pos);
 */
void ble_message_send_fmt(const char *format, ...);
