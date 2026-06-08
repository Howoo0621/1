#pragma once

#include <stdint.h>

/*
 * Button event module.
 * On top of the button HAL it performs software debouncing and falling-edge
 * (press) detection, converting each new press into a one-shot event for
 * higher layers to consume.
 */

/** @brief Press (short) event bitmask for button 1 (BUT1). */
#define BUTTON1_EVENT_BIT       (1u << 0)

/** @brief Press (short) event bitmask for button 2 (BUT2). */
#define BUTTON2_EVENT_BIT       (1u << 1)

/** @brief Press (short) event bitmask for the BOOT button. */
#define BUTTON_BOOT_EVENT_BIT   (1u << 2)

/** @brief Long-press event bitmask for button 1 (BUT1). */
#define BUTTON1_LONG_EVENT_BIT      (1u << 3)

/** @brief Long-press event bitmask for button 2 (BUT2). */
#define BUTTON2_LONG_EVENT_BIT      (1u << 4)

/** @brief Long-press event bitmask for the BOOT button. */
#define BUTTON_BOOT_LONG_EVENT_BIT  (1u << 5)

/**
 * @brief Hold duration, in buttons_poll() ticks, that qualifies as a long
 *        press. With the main loop running at CONTROL_LOOP_MS (10 ms), 150
 *        ticks is about 1.5 s.
 */
#define BUTTON_LONGPRESS_TICKS  150u

/**
 * @brief Initialize the button module and its underlying GPIO.
 *
 * @return None.
 */
void buttons_init(void);

/**
 * @brief Poll and update the button debounce state, returning newly generated press events.
 *
 * Must be called at a fixed period (CONTROL_LOOP_MS) from the main loop. The
 * return value is a button-event bitmask; each stable press falling edge is
 * reported only once (holding does not retrigger).
 *
 * @return Bitmask of new press events, composed of BUTTONx_EVENT_BIT; returns 0 if there is no event.
 */
uint32_t buttons_poll(void);
