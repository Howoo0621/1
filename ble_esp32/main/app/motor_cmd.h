#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "mode_fsm.h"

/*
 * Motor command module — coordinated 6-motor control for the dual-button
 * controller.
 *
 * Data tables (return-step sequence, terrain presets) live at the top of
 * motor_cmd.c; the logic below them does not need to be touched when angles
 * or timing change during testing.
 *
 * Public API used by mode_fsm and main:
 *   - motor_cmd_start_return()   start the ball-return multi-step sequence
 *   - motor_cmd_start_random()   pick a random terrain preset and drive to it
 *   - motor_cmd_stop()           immediately stop all motors, return to idle
 *   - motor_cmd_tick(dt_ms)      advance the step sequencer each control loop
 *   - motor_cmd_is_done()        true once when a full sequence finishes normally
 *   - motor_cmd_is_running()     true when motors are still in motion
 */

/**
 * @brief Initialise the motor-command module; all state reset to idle.
 *
 * @param None.
 * @return None.
 */
void motor_cmd_init(void);

/**
 * @brief Start the ball-return multi-step sequence.
 *
 * Begins at step 1, cycle 1 and submits the first angle set immediately.
 * The tick function advances through the remaining steps and cycles.
 *
 * @param None.
 * @return None.
 */
void motor_cmd_start_return(void);

/**
 * @brief Start the random-terrain mode.
 *
 * Picks a random preset from the terrain table and submits its angles
 * immediately.
 *
 * @param None.
 * @return None.
 */
void motor_cmd_start_random(void);

/**
 * @brief Immediately stop all motors (ESTOP over CAN) and reset to idle.
 *
 * @param None.
 * @return None.
 */
void motor_cmd_stop(void);

/**
 * @brief Advance the step sequencer and hold timers.
 *
 * Must be called every CONTROL_LOOP_MS from the main loop.
 *
 * @param dt_ms Elapsed milliseconds since the last tick.
 * @return None.
 */
void motor_cmd_tick(uint32_t dt_ms);

/**
 * @brief Report whether a motor sequence is currently in progress.
 *
 * @return true if motors are still moving or holding; false if idle.
 */
bool motor_cmd_is_running(void);

/**
 * @brief One-shot completion flag.
 *
 * Returns true exactly once when a full sequence finishes normally, then
 * auto-clears so a stale flag cannot re-trigger the completion path.
 *
 * @return true exactly once per completed sequence.
 */
bool motor_cmd_is_done(void);

/**
 * @brief Return the FSM mode that is currently driving the motor command.
 *
 * Used by lower layers (gateway) to determine which FSM mode to flag as
 * ERROR when a hardware fault (stall, timeout, sensor fault) is detected.
 *
 * @return The active fsm_mode_t, or FSM_MODE_COUNT if no command is running.
 */
fsm_mode_t motor_cmd_active_fsm_mode(void);
