#pragma once

#include <stdint.h>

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
 * @brief Send the local motor status feedback CAN frame.
 *
 * @param base_mode Base mode field, occupying the low 2 bits of the protocol.
 * @param status_code Status code field, occupying the high 3 bits of the protocol.
 * @return None.
 */
void gateway_send_feedback(uint8_t base_mode, uint8_t status_code);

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
