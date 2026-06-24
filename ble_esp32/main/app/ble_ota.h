#pragma once

#include <stdbool.h>
#include <stdint.h>

/**
 * @file ble_ota.h
 * @brief BLE OTA (Over-The-Air) firmware update for the ESP32-C3 gateway.
 *
 * Binary protocol using dedicated OTA data characteristic (0xFFE3):
 *
 *   Phase 1 — Command negotiation (via text RX 0xFFE2):
 *     Host → 0xFFE2:  "OTA_START:<image_size>:<crc32hex>\n"
 *     Device→ 0xFFE1:  "OTA_READY\n"
 *
 *   Phase 2 — Binary data transfer (via OTA data 0xFFE3):
 *     Host → 0xFFE3:  <binary chunk, stop-and-wait ACK>
 *     Device→ 0xFFE1:  "ACK:<seq>:<next_offset>\n"  (after each chunk written OK)
 *     Device→ 0xFFE1:  "NAK:<seq>\n"                (on write error)
 *
 *   Phase 3 — Completion:
 *     Device→ 0xFFE1:  "OTA_DONE\n"         — success, reboots after delay
 *     Device→ 0xFFE1:  "OTA_FAIL:<reason>\n" — failure, stays in normal mode
 *     Device→ 0xFFE1:  "ABORT_OK\n"         — abort acknowledged
 *
 * Design constraints (per EMBD-28):
 * - Binary OTA data uses separate 0xFFE3 characteristic, never pollutes 0xFFE2 text.
 * - Stop-and-wait ACK: host waits for ACK before sending next chunk.
 * - OTA task processes flash writes via FreeRTOS queue, BLE callback is never blocked.
 * - New firmware performs rollback self-check; if it passes, marks OTA valid.
 */

/**
 * @brief OTA state machine states (per EMBD-28)
 */
typedef enum {
    BLE_OTA_IDLE = 0,          /**< Normal mode, not in OTA */
    BLE_OTA_PREPARE,           /**< OTA_START received, esp_ota_begin done, waiting for first chunk */
    BLE_OTA_RECEIVING,         /**< Actively receiving firmware data, writing to flash via queue */
    BLE_OTA_VERIFYING,         /**< All data received, esp_ota_end (image validate) in progress */
    BLE_OTA_READY_TO_BOOT,     /**< esp_ota_end OK, boot partition set, ready to reboot */
    BLE_OTA_REBOOTING,         /**< Delay before esp_restart() */
    BLE_OTA_ERROR,             /**< An error occurred, idle after cleanup */
} ble_ota_state_t;

/**
 * @brief Initialize the BLE OTA module.
 *
 * Creates the OTA task and queue. Must be called from app_main().
 * Sets up the original_rx callback for forwarding non-OTA text.
 *
 * @param original_rx_cb  Gateway's normal BLE RX callback for non-OTA commands
 */
void ble_ota_init(void (*original_rx_cb)(const uint8_t *data, uint16_t len));

/**
 * @brief Called by hal_ble_esp32.c when host writes to OTA data char (0xFFE3).
 *
 * Enqueues the data for the OTA task to process (never blocks NimBLE).
 *
 * @param data  Raw firmware chunk
 * @param len   Chunk length
 */
void ble_ota_on_data_write(const uint8_t *data, uint16_t len);

/**
 * @brief Check if an OTA transfer is currently in progress.
 *
 * @return true if OTA state != IDLE
 */
bool ble_ota_is_active(void);

/**
 * @brief Get current OTA state.
 */
ble_ota_state_t ble_ota_get_state(void);

/**
 * @brief Send a notification over the text TX characteristic (0xFFE1).
 *
 * Called internally by OTA task to send ACK/NAK/PROGRESS/DONE/FAIL.
 * Public so hal_ble_esp32.c can forward OTA text commands.
 */
void ble_ota_send_text(const char *msg);

/**
 * @brief BLE RX interceptor — pass this as the RX callback to hal_ble_init().
 *
 * Checks for OTA_START/ABORT commands on 0xFFE2 text channel;
 * forwards non-OTA text to the original gateway handler.
 */
void ble_ota_rx_handler(const uint8_t *data, uint16_t len);

/**
 * @brief Initialize OTA rollback self-check.
 *
 * Call from app_main() early in startup. If the last OTA set a pending
 * flag but was never confirmed valid, performs self-check (BLE init OK,
 * CAN init OK, NVS readable). If all pass, calls
 * esp_ota_mark_app_valid_cancel_rollback(). If not, the device reverts
 * to the previous firmware on next reboot.
 */
void ble_ota_rollback_check(void);
