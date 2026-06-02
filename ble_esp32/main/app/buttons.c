#include "buttons.h"
#include "hal_button.h"

/*
 * Debounce parameters: the main loop period is CONTROL_LOOP_MS (10 ms);
 * the level is considered stable only after BUTTON_DEBOUNCE_TICKS consecutive
 * samples agree, i.e. about 30 ms.
 */
#define BUTTON_DEBOUNCE_TICKS   3

/** @brief HAL index corresponding to each button event bit. */
static const uint32_t s_event_bit[HAL_BUTTON_COUNT] = {
    BUTTON1_EVENT_BIT,
    BUTTON2_EVENT_BIT,
};

/** @brief Confirmed (debounced) stable state of each button; true means pressed. */
static bool s_stable[HAL_BUTTON_COUNT];

/** @brief Consecutive-sample counter of each button's candidate state, used for debouncing. */
static uint8_t s_counter[HAL_BUTTON_COUNT];

/**
 * @brief Initialize the button module and its underlying GPIO.
 *
 * @return None.
 */
void buttons_init(void)
{
    hal_button_init();
    for (int i = 0; i < HAL_BUTTON_COUNT; i++) {
        s_stable[i]  = false;
        s_counter[i] = 0;
    }
}

/**
 * @brief Poll and update the button debounce state, returning newly generated press events.
 *
 * @return Bitmask of new press events; returns 0 if there is no event.
 */
uint32_t buttons_poll(void)
{
    uint32_t events = 0;

    for (int i = 0; i < HAL_BUTTON_COUNT; i++) {
        bool raw = hal_button_is_pressed((uint8_t)i);

        if (raw == s_stable[i]) {
            /* Matches the stable state, reset the debounce counter. */
            s_counter[i] = 0;
            continue;
        }

        /* Differs from the stable state, accumulate consecutive samples. */
        if (s_counter[i] < BUTTON_DEBOUNCE_TICKS) {
            s_counter[i]++;
        }

        if (s_counter[i] >= BUTTON_DEBOUNCE_TICKS) {
            /* New state is stable; commit it and emit one event on the "release->press" falling edge. */
            s_stable[i]  = raw;
            s_counter[i] = 0;
            if (raw) {
                events |= s_event_bit[i];
            }
        }
    }

    return events;
}
