#pragma once

#include <stdint.h>
#include <stdbool.h>

/*
 * Gateway module.
 * Responsible for parsing host UART commands, validating action safety, sending CAN control frames,
 * handling CAN feedback, and broadcasting configuration.
 * Implements motor queue scheduling to ensure only one motor moves at a time.
 */

/**
 * @brief Initialize the gateway module internal state.
 *
 * @param None.
 * @return None.
 */
void gateway_init(void);

/**
 * @brief Process a single line of command text from the host.
 *
 * @param line '\0'-terminated command string; may be a JSON action, CFG configuration, or comma-separated angle command.
 * @return None.
 */
void gateway_process_line(const char *line);

/**
 * @brief Poll and process all feedback frames received on the CAN bus.
 *
 * @param None.
 * @return None.
 */
void gateway_can_rx_handler(void);

/**
 * @brief Check the CAN controller health and attempt recovery when stopped or bus-off.
 *
 * @param None.
 * @return None.
 */
void gateway_can_health_check(void);

/**
 * @brief Broadcast the current system configuration to all slave nodes over CAN.
 *
 * @param None.
 * @return None.
 */
void gateway_broadcast_config(void);

/** Schedule and advance post-OTA node recovery, CONFIG, and version checks. */
void gateway_post_ota_schedule(uint8_t expected_mask, const char *region);
void gateway_post_ota_tick(void);

/**
 * @brief Update the motor queue scheduler: check the current motor status and start the next motor.
 *
 * @param None.
 * @return None.
 */
void gateway_update_motor_queue(void);

/**
 * @brief Start a bus-wide motor calibration: broadcast the calibrate command to
 *        all slave nodes (same as the host "CALIB" command).
 *
 * Safe to call repeatedly — it is ignored while a calibration is already in
 * progress. Used by the BOOT-button long-press handler.
 *
 * @param None.
 * @return None.
 */
void gateway_start_calibration(void);

/**
 * @brief Report whether a bus-wide calibration is currently in progress.
 *
 * Becomes false once every node has reported its result or the calibration
 * times out. Used to drive the status LED.
 *
 * @param None.
 * @return true while calibration is pending or active, false otherwise.
 */
bool gateway_is_calibrating(void);



/**
 * @brief Trigger an emergency stop (E-STOP) on all connected motor nodes.
 *
 * This function sends a broadcast emergency stop command to all nodes on the
 * CAN bus. Upon receiving this command, each motor controller will immediately
 * halt all motion and enter a safe state. This is a critical safety function
 * intended for use in emergency situations or when a fatal error is detected.
 *
 * @note This is a one-way command; nodes do not acknowledge receipt.
 *       Use with caution as it overrides all active motion commands.
 *
 * @param None.
 * @return None.
 */
void gateway_estop(void);
