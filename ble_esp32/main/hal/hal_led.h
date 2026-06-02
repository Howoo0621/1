#pragma once

#include <stdint.h>

/*
 * LED indicator hardware abstraction layer interface.
 * Wraps addressable RGB LED control so the application layer can display run,
 * communication, and error states.
 */

/**
 * @brief Initialize the RGB LED driver.
 *
 * @param None.
 * @return None.
 */
void hal_led_init(void);

/**
 * @brief Set the RGB LED color.
 *
 * @param r Red brightness, range 0 to 255.
 * @param g Green brightness, range 0 to 255.
 * @param b Blue brightness, range 0 to 255.
 * @return None.
 */
void hal_led_set_color(uint8_t r, uint8_t g, uint8_t b);

/**
 * @brief Turn off the RGB LED.
 *
 * @param None.
 * @return None.
 */
void hal_led_clear(void);
