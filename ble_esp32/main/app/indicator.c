#include "indicator.h"
#include "hal_led.h"

/** @brief Remaining LED-on tick count; decremented on each indicator_tick call. */
static uint8_t blink_timer = 0;

/* ---- continuous blink override (e.g. during calibration) -------------- */

/** @brief True while a continuous blink owns the LED. */
static bool    s_blinking = false;
/** @brief Color shown on the "on" half of the continuous blink. */
static uint8_t s_blink_r, s_blink_g, s_blink_b;
/** @brief Ticks between on/off toggles of the continuous blink. */
static uint8_t s_blink_period = 1;
/** @brief Ticks elapsed in the current half of the continuous blink. */
static uint8_t s_blink_counter = 0;
/** @brief Current phase of the continuous blink; true = LED on. */
static bool    s_blink_on = false;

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
    /* A continuous blink owns the LED; ignore transient status colors. */
    if (s_blinking) {
        return;
    }
    hal_led_set_color(r, g, b);
    blink_timer = duration_ticks;
}

/**
 * @brief Start a continuous blink that overrides the LED until stopped.
 *
 * @return None.
 */
void indicator_set_blinking(uint8_t r, uint8_t g, uint8_t b, uint8_t period_ticks)
{
    s_blinking      = true;
    s_blink_r       = r;
    s_blink_g       = g;
    s_blink_b       = b;
    s_blink_period  = (period_ticks > 0) ? period_ticks : 1;
    s_blink_counter = 0;
    s_blink_on      = true;
    blink_timer     = 0;            /* drop any pending timed color */
    hal_led_set_color(r, g, b);
}

/**
 * @brief Stop the continuous blink and turn the LED off.
 *
 * @return None.
 */
void indicator_stop_blinking(void)
{
    if (!s_blinking) {
        return;
    }
    s_blinking = false;
    s_blink_on = false;
    hal_led_clear();
}

/**
 * @brief Report whether a continuous blink is active.
 *
 * @return true if blinking, false otherwise.
 */
bool indicator_is_blinking(void)
{
    return s_blinking;
}

/**
 * @brief Update the indicator timing state: advance a continuous blink, or
 *        automatically turn off a timed color when it expires.
 *
 * @return None.
 */
void indicator_tick(void)
{
    if (s_blinking) {
        if (++s_blink_counter >= s_blink_period) {
            s_blink_counter = 0;
            s_blink_on = !s_blink_on;
            if (s_blink_on) {
                hal_led_set_color(s_blink_r, s_blink_g, s_blink_b);
            } else {
                hal_led_clear();
            }
        }
        return;
    }

    if (blink_timer > 0) {
        blink_timer--;
        if (blink_timer == 0)
            hal_led_clear();
    }
}
