#include "buttons.h"
#include "hal_button.h"

/*
 * Debounce parameters: the main loop period is CONTROL_LOOP_MS (10 ms);
 * the level is considered stable only after BUTTON_DEBOUNCE_TICKS consecutive
 * samples agree, i.e. about 30 ms.
 */
#define BUTTON_DEBOUNCE_TICKS   3

/** @brief Short-press event bit for each HAL button index. */
static const uint32_t s_event_bit[HAL_BUTTON_COUNT] = {
    [HAL_BUTTON_INDEX_BUT1] = BUTTON1_EVENT_BIT,
    [HAL_BUTTON_INDEX_BUT2] = BUTTON2_EVENT_BIT,
    [HAL_BUTTON_INDEX_BOOT] = BUTTON_BOOT_EVENT_BIT,
};

/** @brief Long-press event bit for each HAL button index. */
static const uint32_t s_long_event_bit[HAL_BUTTON_COUNT] = {
    [HAL_BUTTON_INDEX_BUT1] = BUTTON1_LONG_EVENT_BIT,
    [HAL_BUTTON_INDEX_BUT2] = BUTTON2_LONG_EVENT_BIT,
    [HAL_BUTTON_INDEX_BOOT] = BUTTON_BOOT_LONG_EVENT_BIT,
};

/** @brief Confirmed (debounced) stable state of each button; true means pressed. */
static bool s_stable[HAL_BUTTON_COUNT];

/** @brief Consecutive-sample counter of each button's candidate state, used for debouncing. */
static uint8_t s_counter[HAL_BUTTON_COUNT];

/** @brief Ticks each button has been continuously held since its stable press
 *  (saturates at BUTTON_LONGPRESS_TICKS). */
static uint16_t s_hold_ticks[HAL_BUTTON_COUNT];

/** @brief Whether the long-press event has already fired for the current hold,
 *  so it is emitted only once per press. */
static bool s_long_fired[HAL_BUTTON_COUNT];

/**
 * @brief Initialize the button module and its underlying GPIO.
 *
 * @return None.
 */
void buttons_init(void)
{
    hal_button_init();
    for (int i = 0; i < HAL_BUTTON_COUNT; i++) {
        s_stable[i]     = false;
        s_counter[i]    = 0;
        s_hold_ticks[i] = 0;
        s_long_fired[i] = false;
    }
}

/**
 * @brief Poll and update the button debounce state, returning newly generated
 *        press and long-press events.
 *
 * Each stable press falling edge emits the button's short-press bit once.
 * Continuing to hold for BUTTON_LONGPRESS_TICKS additionally emits the
 * button's long-press bit once; releasing arms it again. A long press is thus
 * always preceded by that button's short-press event earlier in the hold.
 *
 * @return Bitmask of new events (BUTTONx_EVENT_BIT / BUTTONx_LONG_EVENT_BIT);
 *         0 if there is no event.
 */
uint32_t buttons_poll(void)
{
    uint32_t events = 0;

    for (int i = 0; i < HAL_BUTTON_COUNT; i++) {
        bool raw = hal_button_is_pressed((uint8_t)i);

        if (raw != s_stable[i]) {
            /* Differs from the stable state: accumulate consecutive samples. */
            if (s_counter[i] < BUTTON_DEBOUNCE_TICKS) {
                s_counter[i]++;
            }
            if (s_counter[i] >= BUTTON_DEBOUNCE_TICKS) {
                /* New state is stable; commit it and emit one event on the
                 * "release->press" falling edge. */
                s_stable[i]  = raw;
                s_counter[i] = 0;
                if (raw) {
                    events |= s_event_bit[i];
                    s_hold_ticks[i] = 0;
                    s_long_fired[i] = false;
                }
            }
        } else {
            /* Matches the stable state, reset the debounce counter. */
            s_counter[i] = 0;
        }

        /* Long-press: accumulate hold time while the button stays pressed, and
         * fire the long-press event once on crossing the threshold. */
        if (s_stable[i]) {
            if (s_hold_ticks[i] < BUTTON_LONGPRESS_TICKS) {
                s_hold_ticks[i]++;
                if (s_hold_ticks[i] >= BUTTON_LONGPRESS_TICKS && !s_long_fired[i]) {
                    s_long_fired[i] = true;
                    events |= s_long_event_bit[i];
                }
            }
        } else {
            s_hold_ticks[i] = 0;
            s_long_fired[i] = false;
        }
    }

    return events;
}
