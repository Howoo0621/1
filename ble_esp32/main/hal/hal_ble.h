#pragma once

#include <stdint.h>
#include <stdbool.h>

/**
 * @file hal_ble.h
 * @brief BLE serial-passthrough hardware abstraction layer interface
 *
 * This module implements a BLE GATT serial-passthrough service compliant with
 * the Bluetooth SIG standard. It supports connections from iOS and Android
 * devices and is straightforward to certify against international Bluetooth
 * requirements.
 */

/**
 * @brief BLE connection state enumeration
 */
typedef enum {
    HAL_BLE_DISCONNECTED = 0,  /**< Disconnected */
    HAL_BLE_ADVERTISING,       /**< Advertising */
    HAL_BLE_CONNECTED          /**< Connected */
} hal_ble_state_t;

/**
 * @brief BLE receive-data callback function type
 *
 * @param data Buffer holding the received data
 * @param len Data length
 */
typedef void (*hal_ble_rx_callback_t)(const uint8_t *data, uint16_t len);

/**
 * @brief Initialize the BLE serial-passthrough service
 *
 * Configures the BLE stack, creates the GATT service and characteristics,
 * and starts advertising to wait for an iOS device to connect.
 *
 * @param rx_callback Receive-data callback function
 * @return true on successful initialization, false on failure
 */
bool hal_ble_init(hal_ble_rx_callback_t rx_callback);

/**
 * @brief Send data over BLE
 *
 * Sends data to the connected iOS device using GATT notifications.
 *
 * @param data Buffer holding the data to send
 * @param len Data length (recommended not to exceed 512 bytes)
 * @return true on success, false on failure (not connected or buffer full)
 */
bool hal_ble_send(const uint8_t *data, uint16_t len);

/**
 * @brief Get the current BLE connection state
 *
 * @return hal_ble_state_t current state
 */
hal_ble_state_t hal_ble_get_state(void);

/**
 * @brief Disconnect the current BLE connection
 *
 * Actively disconnects from the iOS device and restarts advertising.
 */
void hal_ble_disconnect(void);

/**
 * @brief Set the BLE device name
 *
 * Changes the device name in the advertisement, visible when an iOS device
 * scans for devices.
 *
 * @param name Device name (max 31 bytes)
 * @return true on success, false on failure
 */
bool hal_ble_set_device_name(const char *name);

/**
 * @brief Get the MAC address of the connected device
 *
 * @param mac_addr Output buffer (at least 6 bytes)
 * @return true on success, false if not connected
 */
bool hal_ble_get_peer_addr(uint8_t *mac_addr);

/**
 * @brief Log the current BLE status to the serial console
 *
 * Prints the advertised device name, connection state, host-sync flag,
 * whether the controller is actively advertising, the local BLE address,
 * and the active connection handle. Intended for periodic diagnostics.
 */
void hal_ble_log_status(void);
