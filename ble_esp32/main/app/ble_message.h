#pragma once

#include <stdint.h>
#include <stddef.h>

/**
 * @file ble_message.h
 * @brief Dual-channel BLE and UART message send interface
 *
 * Provides a unified message send interface that automatically sends messages
 * over both UART and BLE. Intended to replace direct use of printf, ensuring
 * BLE users can also see important status and error information.
 */

/**
 * @brief Send a fixed string message over both UART and BLE.
 *
 * @param msg The message string to send (must be \0-terminated).
 */
void ble_message_send(const char *msg);

/**
 * @brief Send a formatted message over both UART and BLE.
 *
 * Supports printf-style format strings.
 *
 * @param format Format string.
 * @param ... Variadic arguments.
 *
 * @note The internal buffer is 256 bytes; overly long messages are truncated.
 *
 * @example
 * ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%d, \"pos\":%.2f}\n", id, pos);
 */
void ble_message_send_fmt(const char *format, ...);
