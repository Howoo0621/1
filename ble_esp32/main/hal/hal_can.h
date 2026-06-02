#pragma once

#include <stdint.h>
#include <stdbool.h>

/*
 * CAN bus hardware abstraction layer interface.
 * Wraps the ESP32 TWAI driver details and provides the upper layers with CAN
 * frame transmit/receive, status query, and fault-recovery capabilities.
 */

/**
 * @brief CAN/TWAI controller run state.
 */
typedef enum {
    /** @brief The CAN controller is running and can transmit/receive frames normally. */
    HAL_CAN_STATE_RUNNING,

    /** @brief CAN bus-off state, usually triggered by a severe bus error; requires recovery. */
    HAL_CAN_STATE_BUS_OFF,

    /** @brief The CAN controller is stopped and must be restarted before it can transmit/receive frames. */
    HAL_CAN_STATE_STOPPED,

    /** @brief Unknown state that cannot be identified or for which the query failed. */
    HAL_CAN_STATE_UNKNOWN
} hal_can_state_t;

/**
 * @brief Initialize the CAN/TWAI driver and start the controller.
 *
 * @param None.
 * @return None.
 */
void hal_can_init(void);

/**
 * @brief Transmit one standard CAN data frame.
 *
 * @param id CAN frame identifier; this project uses a standard-frame ID to denote the target or source node.
 * @param data Pointer to the buffer with the data to send; at most the first 8 bytes are sent.
 * @param len Length of the data to send, in bytes; values greater than 8 are truncated to 8.
 * @param timeout_ms Transmit-wait timeout, in milliseconds.
 * @return true on successful transmission; false on timeout or driver error.
 */
bool hal_can_send(uint32_t id, const uint8_t *data, uint8_t len, uint32_t timeout_ms);

/**
 * @brief Receive one CAN data frame.
 *
 * @param id Output parameter; on success, the CAN frame identifier is written here.
 * @param data Output parameter; on success, the frame data is written here. The caller must provide at least 8 bytes of space.
 * @param len Output parameter; on success, the valid data length is written here, in bytes.
 * @param timeout_ms Receive-wait timeout, in milliseconds; 0 means a non-blocking poll.
 * @return true if a valid frame was received; false on timeout or driver error.
 */
bool hal_can_receive(uint32_t *id, uint8_t *data, uint8_t *len, uint32_t timeout_ms);

/**
 * @brief Get the current CAN/TWAI controller state.
 *
 * @param None.
 * @return hal_can_state_t current controller state; returns HAL_CAN_STATE_UNKNOWN if the query fails.
 */
hal_can_state_t hal_can_get_state(void);

/**
 * @brief Initiate the CAN bus-off recovery procedure.
 *
 * @param None.
 * @return None.
 */
void hal_can_recover(void);

/**
 * @brief Restart a stopped CAN/TWAI controller.
 *
 * @param None.
 * @return None.
 */
void hal_can_restart(void);

/**
 * @brief Get the CAN error counters
 *
 * Reads the transmit error counter (TEC) and receive error counter (REC) to
 * monitor bus health. TEC/REC > 127 indicates the Error-Passive state, > 255
 * indicates Bus-Off.
 *
 * @param tec Output parameter, transmit error counter
 * @param rec Output parameter, receive error counter
 * @return true on success, false on failure
 */
bool hal_can_get_error_counters(uint8_t *tec, uint8_t *rec);

/**
 * @brief Get CAN traffic counters accumulated since boot.
 *
 * Unlike the error counters, these report whether frames are actually flowing:
 * a rising tx_ok with rx stuck at 0 is the classic "nobody is answering on the
 * bus" signature. Any output pointer may be NULL to skip it.
 *
 * @param tx_ok   Output, successfully transmitted frame count.
 * @param tx_fail Output, failed transmit count (timeout / no ACK).
 * @param rx      Output, received frame count.
 * @return None.
 */
void hal_can_get_traffic_counters(uint32_t *tx_ok, uint32_t *tx_fail, uint32_t *rx);

/**
 * @brief Print a comprehensive one-line CAN status (state + errors + traffic)
 *        to the serial console, for live debugging of CAN communication.
 *
 * @param None.
 * @return None.
 */
void hal_can_log_status(void);
