#pragma once

#include <stdbool.h>

/*
 * Firmware-over-CAN OTA bridge.
 *
 * The host sends, over the master's UART:
 *     OTA,<node>,<size>,<crc32hex>\n
 * then an XMODEM-1K transfer of the raw application .bin.
 *
 * The master reboots the target slave into its CAN bootloader, then forwards
 * the image to it over CAN using the protocol in
 * motor_control_apm32/common/ota_protocol.h.
 *
 * IMPORTANT: while the XMODEM transfer is active the master must not print
 * JSON/text to the host UART (it would corrupt the binary stream); progress is
 * reported over BLE only, and the final result over both once the transfer ends.
 */

/**
 * @brief If `line` is an "OTA," command, run the whole transfer and return true.
 *        Otherwise return false so the gateway can parse it as something else.
 *        Runs synchronously on the caller's task (the UART RX task).
 */
bool ota_try_handle_command(const char *line);

/**
 * @brief True while an OTA transfer is in progress.
 *
 * Other tasks MUST consult this and stay completely off the host UART and the
 * CAN RX queue while it is true: any stray UART byte corrupts the XMODEM
 * stream, and any concurrent hal_can_receive() steals the bootloader's CAN
 * response frames from the OTA state machine. See main.c (diag task + main loop).
 */
bool ota_is_active(void);
