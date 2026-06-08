#pragma once

#include <stdint.h>
#include <stdbool.h>

/*
 * Button input hardware abstraction layer interface.
 * Wraps initialization and raw level reads of the on-board button GPIOs;
 * buttons are active-low. Debouncing and edge detection are handled by the
 * higher-level buttons module.
 */

/** @brief HAL index of user button 1 (BUT1). */
#define HAL_BUTTON_INDEX_BUT1   0
/** @brief HAL index of user button 2 (BUT2). */
#define HAL_BUTTON_INDEX_BUT2   1
/** @brief HAL index of the BOOT button (ESP32-C3 strapping pin, IO9). Read
 *  as an ordinary input after boot; long-pressed to start calibration. */
#define HAL_BUTTON_INDEX_BOOT   2

/** @brief Number of system buttons (BUT1, BUT2, BOOT). */
#define HAL_BUTTON_COUNT    3

/**
 * @brief Initialize all button input GPIOs (input mode, pull-up enabled).
 *
 * @param None.
 * @return None.
 */
void hal_button_init(void);

/**
 * @brief Read whether the specified button is currently pressed.
 *
 * Buttons are active-low: returns true when the GPIO reads a low level.
 *
 * @param index Button index, range 0 to HAL_BUTTON_COUNT-1.
 * @return true if pressed, false if released or the index is invalid.
 */
bool hal_button_is_pressed(uint8_t index);
