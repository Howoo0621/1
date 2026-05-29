#pragma once

#include <stdint.h>

/*
 * UART 硬件抽象层接口。
 * 用于接收上位机下发的串口命令，当前工程主要读取文本协议行。
 */

/**
 * @brief 初始化 UART 外设和驱动缓冲区。
 *
 * @param 无。
 * @return 无。
 */
void hal_uart_init(void);

/**
 * @brief 从 UART 接收缓冲区读取数据。
 *
 * @param buf 输出缓冲区，用于保存读取到的字节数据。
 * @param max_len 最多读取的字节数，必须小于或等于 buf 实际容量。
 * @param timeout_ms 读取等待超时时间，单位毫秒。
 * @return int 实际读取到的字节数；超时或无数据时返回 0。
 */
int hal_uart_read(uint8_t *buf, int max_len, uint32_t timeout_ms);
