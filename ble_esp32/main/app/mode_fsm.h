#pragma once

#include <stdint.h>

/*
 * Mode finite-state machine.
 * Each of the two buttons (RETURN / RANDOM) runs an independent FSM with four
 * states (IDLE / RUNNING / FINISHED / ERROR). The FSM enforces mutual
 * exclusion — only one mode can be RUNNING at a time — and issues the
 * corresponding motor command on every state transition. The LED effect is
 * not driven here: the main loop polls mode_fsm_get_state() each tick and
 * maps the current state to a lightshow effect.
 */

/** @brief Mode FSM state enumeration. */
typedef enum {
    FSM_STATE_IDLE = 0,   /**< Waiting for user input. */
    FSM_STATE_RUNNING,    /**< Mode is actively executing. */
    FSM_STATE_FINISHED,   /**< Mode completed normally; transitional display state. */
    FSM_STATE_ERROR       /**< Mode execution failed; stays until explicitly cleared. */
} fsm_state_t;

/** @brief Mode identifier enumeration. */
typedef enum {
    FSM_MODE_RETURN = 0,  /**< Ball-return mode (button A). */
    FSM_MODE_RANDOM,      /**< Random-terrain mode (button B). */
    FSM_MODE_COUNT        /**< Number of modes (not a valid mode). */
} fsm_mode_t;


/**
 * @brief Initialise the mode FSM; both modes start in IDLE.
 *
 * Must be called after hal_ble_init() because it emits a BLE message.
 *
 * @param None.
 * @return None.
 */
void mode_fsm_init(void);

/**
 * @brief Handle a button-press event for the given mode.
 *
 * IDLE / FINISHED → starts the mode (stops the other mode first if it is
 * RUNNING). RUNNING → stops the mode. ERROR → clears the error and retries
 * the mode (starts it again).
 *
 * @param mode The mode whose button was pressed.
 * @return None.
 */
void mode_fsm_on_button(fsm_mode_t mode);

/**
 * @brief Advance the FSM timers and evaluate automatic transitions.
 *
 * Must be called every CONTROL_LOOP_MS from the main loop.
 *
 * @param dt_ms Elapsed milliseconds since the last tick.
 * @return None.
 */
void mode_fsm_tick(uint32_t dt_ms);

/**
 * @brief Return the current state of the given mode.
 *
 * @param mode The mode to query.
 * @return Current fsm_state_t; returns FSM_STATE_IDLE if mode is invalid.
 */
fsm_state_t mode_fsm_get_state(fsm_mode_t mode);

/**
 * @brief Force the given mode into the ERROR state.
 *
 * Used to signal an external fault (e.g. motor stall, CAN bus-off).
 *
 * @param mode The mode to flag as errored.
 * @return None.
 */
void mode_fsm_report_error(fsm_mode_t mode);

/**
 * @brief Clear the ERROR state on the given mode and return it to IDLE.
 *
 * Has no effect if the mode is not currently in ERROR.
 *
 * @param mode The mode to recover.
 * @return None.
 */
void mode_fsm_clear_error(fsm_mode_t mode);
