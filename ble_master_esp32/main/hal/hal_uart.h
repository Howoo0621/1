#pragma once

#include <stdint.h>

/*
 * UART hardware abstraction layer interface.
 * Used to receive serial commands from the host; this project mainly reads
 * text-protocol lines.
 */

/**
 * @brief Initialize the UART peripheral and driver buffers.
 *
 * @param None.
 * @return None.
 */
void hal_uart_init(void);

/**
 * @brief Read data from the UART receive buffer.
 *
 * @param buf Output buffer used to store the bytes read.
 * @param max_len Maximum number of bytes to read; must be less than or equal to the actual capacity of buf.
 * @param timeout_ms Read-wait timeout, in milliseconds.
 * @return int Number of bytes actually read; returns 0 on timeout or when no data is available.
 */
int hal_uart_read(uint8_t *buf, int max_len, uint32_t timeout_ms);
