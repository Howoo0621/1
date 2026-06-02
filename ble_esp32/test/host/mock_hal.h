#pragma once
/*
 * Host-side mock implementations of the button and strip HALs, so that the
 * pure-logic app modules (buttons.c, lightshow.c) can be unit-tested natively
 * without ESP-IDF or hardware.
 */
#include <stdint.h>
#include <stdbool.h>

#include "hal_button.h"
#include "hal_strip.h"

/** @brief Number of pixels the mock strip HAL reports per strip. */
#define MOCK_STRIP_LEDS     6

/* ---- button mock control -------------------------------------------- */

/** Set the raw pressed state (true = pressed/low) of a mock button. */
void mock_button_set(uint8_t idx, bool pressed);

/** Reset all mock buttons to released. */
void mock_buttons_reset(void);

/* ---- strip mock inspection ------------------------------------------ */

typedef struct { uint8_t r, g, b; } mock_rgb_t;

/** Per-strip pixel buffer, reflecting the last set_pixel/fill/clear writes. */
extern mock_rgb_t mock_pixels[HAL_STRIP_COUNT][MOCK_STRIP_LEDS];

/** Per-strip count of hal_strip_refresh() calls. */
extern int mock_refresh_count[HAL_STRIP_COUNT];

/** Per-strip count of hal_strip_clear() calls. */
extern int mock_clear_count[HAL_STRIP_COUNT];

/** Clear all recorded strip state (pixels, counts). */
void mock_strip_reset(void);

/** True if every pixel of the given strip is fully off (0,0,0). */
bool mock_strip_all_zero(uint8_t strip);
