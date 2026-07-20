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

/**
 * @brief Update the motor queue scheduler: check the current motor status and start the next motor.
 *
 * @param None.
 * @return None.
 */
void gateway_update_motor_queue(void);

/**
 * @brief Timestamp sentinel for firmware-internal submissions (buttons / mode
 *        sequences). External host/BLE clients send wall-clock epoch-ms
 *        timestamps that feed the monotonic replay guard; internal callers have
 *        no epoch clock (only uptime ms), so they pass this sentinel to skip the
 *        guard entirely and avoid polluting last_valid_timestamp. Never a value
 *        a real client would send.
 */
#define GATEWAY_TS_INTERNAL (-1LL)

/**
 * @brief Execute a multi-motor target-angle command programmatically.
 *
 * @param ts            Wall-clock epoch-ms timestamp for external commands
 *                      (monotonic replay guard), or GATEWAY_TS_INTERNAL for
 *                      firmware-generated submissions.
 * @param a1..a6        Motor heights (HEIGHT_CMD_MIN..HEIGHT_CMD_MAX), -1 = skip.
 * @param current_limit  Max adjacent height diff; pass a large value (e.g. 999)
 *                       for trusted pre-defined sequences like ball-return.
 */
void execute_gateway_commands(long long ts,
                              float a1, float a2, float a3,
                              float a4, float a5, float a6,
                              float current_limit);

/**
 * @brief Check whether the motor queue is completely idle.
 *
 * @return true if no motor is executing and the queue contains no pending tasks.
 */
bool gateway_is_queue_idle(void);

/**
 * @brief Immediately stop all motors (emergency-stop broadcast over CAN) and
 *        clear the motor queue. Used by motor_cmd when a mode is cancelled.
 */
void gateway_estop(void);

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
