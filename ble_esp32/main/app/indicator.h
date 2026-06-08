#pragma once

#include <stdint.h>
#include <stdbool.h>

/*
 * LED status indicator module.
 * On top of the hardware LED HAL it manages color and blink duration, used to
 * signal communication, error, and operating status.
 */

/**
 * @brief Set the status indicator LED color and duration.
 *
 * @param r Red brightness, range 0 to 255.
 * @param g Green brightness, range 0 to 255.
 * @param b Blue brightness, range 0 to 255.
 * @param duration_ticks Number of ticks to stay lit; each indicator_tick call consumes 1 tick.
 * @return None.
 */
void indicator_set(uint8_t r, uint8_t g, uint8_t b, uint8_t duration_ticks);

/**
 * @brief Start a continuous blink that overrides the LED until stopped.
 *
 * While blinking is active, indicator_tick() toggles the LED between the given
 * color and off every @p period_ticks ticks, and indicator_set() calls are
 * ignored — so transient status blinks (e.g. CAN feedback) cannot disturb it.
 * Used to signal a long-running operation such as a bus-wide calibration.
 *
 * @param r Red brightness, range 0 to 255.
 * @param g Green brightness, range 0 to 255.
 * @param b Blue brightness, range 0 to 255.
 * @param period_ticks Ticks between on/off toggles; clamped to a minimum of 1.
 * @return None.
 */
void indicator_set_blinking(uint8_t r, uint8_t g, uint8_t b, uint8_t period_ticks);

/**
 * @brief Stop the continuous blink started by indicator_set_blinking() and
 *        turn the LED off. No-op if no blink is active.
 *
 * @return None.
 */
void indicator_stop_blinking(void);

/**
 * @brief Report whether a continuous blink (indicator_set_blinking) is active.
 *
 * @return true if blinking, false otherwise.
 */
bool indicator_is_blinking(void);

/**
 * @brief Update the indicator timing state: advance a continuous blink, or
 *        automatically turn off a timed color when it expires.
 *
 * @return None.
 */
void indicator_tick(void);
