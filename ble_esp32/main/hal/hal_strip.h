#pragma once

#include <stdint.h>

/*
 * External WS2812 LED strip hardware abstraction layer interface.
 * Wraps two channels of addressable RGB strips (RMT TX driver) for use by the
 * upper-layer lighting-effect state machine.
 * Independent of the on-board status LED (hal_led).
 */

/** @brief Number of external strips (strip 1, strip 2). */
#define HAL_STRIP_COUNT     2

/**
 * @brief Initialize all external WS2812 strips (RMT backend).
 *
 * @param None.
 * @return None.
 */
void hal_strip_init(void);

/**
 * @brief Return the number of LEDs on the specified strip.
 *
 * @param strip Strip index, range 0 to HAL_STRIP_COUNT-1.
 * @return Number of WS2812 LEDs on the strip; returns 0 if the index is invalid.
 */
uint16_t hal_strip_led_count(uint8_t strip);

/**
 * @brief Set the color of a single LED on the specified strip (writes to cache only; call refresh to take effect).
 *
 * @param strip Strip index, range 0 to HAL_STRIP_COUNT-1.
 * @param led   LED index, range 0 to hal_strip_led_count()-1.
 * @param r     Red brightness, range 0 to 255.
 * @param g     Green brightness, range 0 to 255.
 * @param b     Blue brightness, range 0 to 255.
 * @return None.
 */
void hal_strip_set_pixel(uint8_t strip, uint16_t led, uint8_t r, uint8_t g, uint8_t b);

/**
 * @brief Fill an entire strip with a single color (writes to cache only; call refresh to take effect).
 *
 * @param strip Strip index, range 0 to HAL_STRIP_COUNT-1.
 * @param r     Red brightness, range 0 to 255.
 * @param g     Green brightness, range 0 to 255.
 * @param b     Blue brightness, range 0 to 255.
 * @return None.
 */
void hal_strip_fill(uint8_t strip, uint8_t r, uint8_t g, uint8_t b);

/**
 * @brief Output the strip cache contents to the hardware so the set colors actually light up.
 *
 * @param strip Strip index, range 0 to HAL_STRIP_COUNT-1.
 * @return None.
 */
void hal_strip_refresh(uint8_t strip);

/**
 * @brief Turn off all LEDs on the specified strip and apply immediately.
 *
 * @param strip Strip index, range 0 to HAL_STRIP_COUNT-1.
 * @return None.
 */
void hal_strip_clear(uint8_t strip);
