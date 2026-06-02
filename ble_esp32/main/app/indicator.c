#include "indicator.h"
#include "hal_led.h"

/** @brief Remaining LED-on tick count; decremented on each indicator_tick call. */
static uint8_t blink_timer = 0;

/**
 * @brief Set the status indicator LED color and duration.
 *
 * @param r Red brightness, range 0 to 255.
 * @param g Green brightness, range 0 to 255.
 * @param b Blue brightness, range 0 to 255.
 * @param duration_ticks Number of ticks to stay lit; each indicator_tick call consumes 1 tick.
 * @return None.
 */
void indicator_set(uint8_t r, uint8_t g, uint8_t b, uint8_t duration_ticks)
{
    hal_led_set_color(r, g, b);
    blink_timer = duration_ticks;
}

/**
 * @brief Update the indicator timing state and automatically turn off the LED when it expires.
 *
 * @return None.
 */
void indicator_tick(void)
{
    if (blink_timer > 0) {
        blink_timer--;
        if (blink_timer == 0)
            hal_led_clear();
    }
}
