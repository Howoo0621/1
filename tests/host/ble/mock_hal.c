#include "mock_hal.h"

#include <string.h>

/* ---- button mock ---------------------------------------------------- */

static bool s_button_pressed[HAL_BUTTON_COUNT];

void mock_button_set(uint8_t idx, bool pressed)
{
    if (idx < HAL_BUTTON_COUNT) {
        s_button_pressed[idx] = pressed;
    }
}

void mock_buttons_reset(void)
{
    memset(s_button_pressed, 0, sizeof(s_button_pressed));
}

void hal_button_init(void)
{
    /* nothing to do on host */
}

bool hal_button_is_pressed(uint8_t index)
{
    if (index >= HAL_BUTTON_COUNT) {
        return false;
    }
    return s_button_pressed[index];
}

/* ---- strip mock ----------------------------------------------------- */

mock_rgb_t mock_pixels[HAL_STRIP_COUNT][MOCK_STRIP_LEDS];
int mock_refresh_count[HAL_STRIP_COUNT];
int mock_clear_count[HAL_STRIP_COUNT];

void mock_strip_reset(void)
{
    memset(mock_pixels, 0, sizeof(mock_pixels));
    memset(mock_refresh_count, 0, sizeof(mock_refresh_count));
    memset(mock_clear_count, 0, sizeof(mock_clear_count));
}

bool mock_strip_all_zero(uint8_t strip)
{
    if (strip >= HAL_STRIP_COUNT) {
        return true;
    }
    for (int i = 0; i < MOCK_STRIP_LEDS; i++) {
        if (mock_pixels[strip][i].r || mock_pixels[strip][i].g ||
            mock_pixels[strip][i].b) {
            return false;
        }
    }
    return true;
}

void hal_strip_init(void)
{
    mock_strip_reset();
}

uint16_t hal_strip_led_count(uint8_t strip)
{
    (void)strip;
    return MOCK_STRIP_LEDS;
}

void hal_strip_set_pixel(uint8_t strip, uint16_t led, uint8_t r, uint8_t g, uint8_t b)
{
    if (strip >= HAL_STRIP_COUNT || led >= MOCK_STRIP_LEDS) {
        return;
    }
    mock_pixels[strip][led].r = r;
    mock_pixels[strip][led].g = g;
    mock_pixels[strip][led].b = b;
}

void hal_strip_fill(uint8_t strip, uint8_t r, uint8_t g, uint8_t b)
{
    if (strip >= HAL_STRIP_COUNT) {
        return;
    }
    for (int i = 0; i < MOCK_STRIP_LEDS; i++) {
        mock_pixels[strip][i].r = r;
        mock_pixels[strip][i].g = g;
        mock_pixels[strip][i].b = b;
    }
}

void hal_strip_refresh(uint8_t strip)
{
    if (strip < HAL_STRIP_COUNT) {
        mock_refresh_count[strip]++;
    }
}

void hal_strip_clear(uint8_t strip)
{
    if (strip >= HAL_STRIP_COUNT) {
        return;
    }
    mock_clear_count[strip]++;
    for (int i = 0; i < MOCK_STRIP_LEDS; i++) {
        mock_pixels[strip][i].r = 0;
        mock_pixels[strip][i].g = 0;
        mock_pixels[strip][i].b = 0;
    }
}
