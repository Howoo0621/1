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

/**
 * @brief Write raw bytes to the host UART (blocking until queued).
 *
 * Used by the firmware-over-CAN OTA path for the binary XMODEM handshake,
 * which needs precise control bytes rather than buffered text. Do not
 * interleave printf()/JSON on this UART while an XMODEM transfer is active.
 *
 * @param data Bytes to send.
 * @param len  Number of bytes.
 * @return int Number of bytes written, or negative on error.
 */
int hal_uart_write(const uint8_t *data, int len);
