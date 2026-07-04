#pragma once

#include <stdbool.h>

/*
 * Firmware-over-CAN OTA bridge.
 *
 * The host sends, over the master's UART:
 *     OTA,<node>,<size>,<crc32hex>\n     (application image)
 *     OTABL,<node>,<size>,<crc32hex>\n   (bootloader image, phase B)
 * each followed by an XMODEM-1K transfer of the raw .bin.
 *
 * OTA reboots the target into its CAN bootloader, which writes the app region.
 * OTA accepts node 255 as app-broadcast: the running apps receive CONFIG target
 * 0, then the bootloader OTA protocol uses node 0xFF.
 * OTABL puts the running app into bootloader-receive mode (CONFIG 0xB2), and
 * the app writes its own 16 KB boot region (the bootloader cannot rewrite
 * itself). OTABL is intentionally single-node only; broadcasting a bootloader
 * erase/write would risk bricking every node at once. Together the single-node
 * OTABL path and OTA path make the entire firmware field-updatable over CAN.
 * Both use the protocol in motor_control_apm32/common/ota_protocol.h.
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
 * @brief If `line` is an "OTABL," command, flash the target's 16 KB BOOTLOADER
 *        region over CAN (phase B of a combined firmware update) and return
 *        true; otherwise return false.
 *
 * Same XMODEM-1K + CAN flow as ota_try_handle_command(), but the target's
 * running app writes its own boot region (CONFIG 0xB2) instead of its
 * bootloader writing the app. Send the BOOTLOADER .bin (linked at 0x08000000).
 *
 * DANGER: while the transfer is in flight the node has no valid bootloader; a
 * power loss bricks it (SWD recovery only). Run only with stable power.
 */
bool ota_try_handle_bootloader_command(const char *line);

/**
 * @brief Test-only HIL fault injection command. Accepts
 *        "OTAINJECT,drop_data,<seq>", "OTAINJECT,drop_ack,<seq>", or
 *        "OTAINJECT,clear". The configured drop is consumed once by the next
 *        CAN OTA DATA transfer and then clears itself.
 */
bool ota_try_handle_inject_command(const char *line);

/**
 * @brief True while an OTA transfer is in progress.
 *
 * Other tasks MUST consult this and stay completely off the host UART and the
 * CAN RX queue while it is true: any stray UART byte corrupts the XMODEM
 * stream, and any concurrent hal_can_receive() steals the bootloader's CAN
 * response frames from the OTA state machine. See main.c (diag task + main loop).
 */
bool ota_is_active(void);
