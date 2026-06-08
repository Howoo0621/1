/*
 * Host unit tests for lightshow.c (per-strip pattern state machine + rendering).
 * Pattern order: OFF -> SOLID -> BLINK -> BREATHE -> RAINBOW -> (wrap) OFF.
 */
#include "minunit.h"
#include "mock_hal.h"
#include "lightshow.h"

/* Both strips power up in the OFF pattern. */
static void test_init_off(void)
{
    lightshow_init();
    CHECK(lightshow_get_pattern(0) == LIGHT_PATTERN_OFF, "strip 0 starts OFF");
    CHECK(lightshow_get_pattern(1) == LIGHT_PATTERN_OFF, "strip 1 starts OFF");
}

/* next_pattern cycles through every pattern and wraps back to OFF. */
static void test_cycle_sequence(void)
{
    lightshow_init();
    const light_pattern_t seq[] = {
        LIGHT_PATTERN_SOLID, LIGHT_PATTERN_BLINK, LIGHT_PATTERN_BREATHE,
        LIGHT_PATTERN_RAINBOW, LIGHT_PATTERN_OFF,
    };
    for (int i = 0; i < 5; i++) {
        lightshow_next_pattern(0);
        CHECK(lightshow_get_pattern(0) == seq[i], "cycle advances in order");
    }
}

/* Advancing one strip does not disturb the other. */
static void test_independence(void)
{
    lightshow_init();
    lightshow_next_pattern(0);
    CHECK(lightshow_get_pattern(0) == LIGHT_PATTERN_SOLID, "strip 0 advanced");
    CHECK(lightshow_get_pattern(1) == LIGHT_PATTERN_OFF, "strip 1 unaffected");
}

/* Out-of-range indices are handled safely. */
static void test_invalid_index(void)
{
    lightshow_init();
    CHECK(lightshow_get_pattern(99) == LIGHT_PATTERN_OFF, "invalid index reads OFF");
    lightshow_next_pattern(99);   /* must not crash or corrupt valid strips */
    CHECK(lightshow_get_pattern(0) == LIGHT_PATTERN_OFF, "valid strip unchanged");
}

/* OFF clears the strip and leaves every pixel dark. */
static void test_off_renders_clear(void)
{
    lightshow_init();
    lightshow_tick();
    CHECK(mock_clear_count[0] >= 1, "OFF clears strip 0");
    CHECK(mock_strip_all_zero(0), "OFF leaves all pixels dark");
}

/* SOLID is static: it lights the strip and refreshes only once on entry. */
static void test_solid_static_refresh_once(void)
{
    lightshow_init();
    lightshow_next_pattern(0);            /* -> SOLID */
    lightshow_tick();
    int after_first = mock_refresh_count[0];
    CHECK(after_first == 1, "SOLID refreshes once on entry");
    CHECK(!mock_strip_all_zero(0), "SOLID lights pixels");
    lightshow_tick();
    CHECK(mock_refresh_count[0] == after_first, "static SOLID does not refresh again");
}

/* BLINK is animated: it refreshes on every tick. */
static void test_blink_animates_every_tick(void)
{
    lightshow_init();
    lightshow_next_pattern(0);            /* -> SOLID */
    lightshow_next_pattern(0);            /* -> BLINK */
    int before = mock_refresh_count[0];
    lightshow_tick();
    lightshow_tick();
    lightshow_tick();
    CHECK(mock_refresh_count[0] == before + 3, "BLINK refreshes every tick");
}

/* RAINBOW renders colored pixels and refreshes. */
static void test_rainbow_lights_pixels(void)
{
    lightshow_init();
    for (int i = 0; i < 4; i++) lightshow_next_pattern(0);   /* -> RAINBOW */
    lightshow_tick();
    CHECK(mock_refresh_count[0] >= 1, "RAINBOW refreshes");
    CHECK(!mock_strip_all_zero(0), "RAINBOW lights pixels");
}

int main(void)
{
    printf("test_lightshow\n");
    RUN(test_init_off);
    RUN(test_cycle_sequence);
    RUN(test_independence);
    RUN(test_invalid_index);
    RUN(test_off_renders_clear);
    RUN(test_solid_static_refresh_once);
    RUN(test_blink_animates_every_tick);
    RUN(test_rainbow_lights_pixels);
    return SUMMARY();
}
