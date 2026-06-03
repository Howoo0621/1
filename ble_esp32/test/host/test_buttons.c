/*
 * Host unit tests for buttons.c (software debounce + falling-edge detection).
 * Debounce requires BUTTON_DEBOUNCE_TICKS (3) consecutive agreeing samples.
 */
#include "minunit.h"
#include "mock_hal.h"
#include "buttons.h"

/* Idle: polling with no button pressed never produces an event. */
static void test_no_press(void)
{
    mock_buttons_reset();
    buttons_init();
    CHECK(buttons_poll() == 0, "idle poll returns 0");
    CHECK(buttons_poll() == 0, "idle stays 0");
}

/* A press is reported only after the debounce window, exactly once. */
static void test_debounce_press(void)
{
    mock_buttons_reset();
    buttons_init();
    mock_button_set(0, true);
    CHECK(buttons_poll() == 0, "tick 1: still debouncing");
    CHECK(buttons_poll() == 0, "tick 2: still debouncing");
    CHECK(buttons_poll() == BUTTON1_EVENT_BIT, "tick 3: press event emitted");
}

/* Holding the button does not re-emit the event. */
static void test_hold_no_retrigger(void)
{
    mock_buttons_reset();
    buttons_init();
    mock_button_set(0, true);
    buttons_poll();
    buttons_poll();
    CHECK(buttons_poll() == BUTTON1_EVENT_BIT, "press fires once");
    CHECK(buttons_poll() == 0, "held: no retrigger");
    CHECK(buttons_poll() == 0, "still held: still no event");
}

/* Release produces no event; a later press fires again. */
static void test_release_then_repress(void)
{
    mock_buttons_reset();
    buttons_init();
    mock_button_set(0, true);
    for (int i = 0; i < 3; i++) buttons_poll();   /* commit pressed */

    mock_button_set(0, false);
    uint32_t rel = 0;
    for (int i = 0; i < 3; i++) rel |= buttons_poll();
    CHECK(rel == 0, "release produces no press event");

    mock_button_set(0, true);
    uint32_t again = 0;
    for (int i = 0; i < 3; i++) again |= buttons_poll();
    CHECK(again == BUTTON1_EVENT_BIT, "re-press fires again");
}

/* A short bounce shorter than the debounce window is rejected. */
static void test_bounce_rejected(void)
{
    mock_buttons_reset();
    buttons_init();
    mock_button_set(0, true);
    CHECK(buttons_poll() == 0, "bounce tick 1: no event yet");
    mock_button_set(0, false);                    /* bounces back early */
    CHECK(buttons_poll() == 0, "bounce settled: no event");
    CHECK(buttons_poll() == 0, "still no event");
}

/* The two buttons are independent and map to their own event bits. */
static void test_two_buttons_independent(void)
{
    mock_buttons_reset();
    buttons_init();
    mock_button_set(1, true);
    uint32_t ev = 0;
    for (int i = 0; i < 3; i++) ev |= buttons_poll();
    CHECK(ev == BUTTON2_EVENT_BIT, "button 2 emits its own bit");
    CHECK((ev & BUTTON1_EVENT_BIT) == 0, "button 1 not triggered");
}

/* Holding a button past the long-press threshold fires its long-press bit
 * exactly once, after its short-press event. */
static void test_longpress_fires_once(void)
{
    mock_buttons_reset();
    buttons_init();
    mock_button_set(0, true);

    uint32_t accumulated = 0;
    int long_count = 0;
    for (unsigned i = 0; i < BUTTON_LONGPRESS_TICKS + 10; i++) {
        uint32_t ev = buttons_poll();
        accumulated |= ev;
        if (ev & BUTTON1_LONG_EVENT_BIT) long_count++;
    }
    CHECK(accumulated & BUTTON1_EVENT_BIT, "short press fires during the hold");
    CHECK(long_count == 1, "long press fires exactly once");

    /* Keep holding: the long-press must not retrigger. */
    uint32_t more = 0;
    for (int i = 0; i < 20; i++) more |= buttons_poll();
    CHECK((more & BUTTON1_LONG_EVENT_BIT) == 0, "held: long press not retriggered");
}

/* A press released before the threshold fires the short event but no long. */
static void test_short_press_no_long(void)
{
    mock_buttons_reset();
    buttons_init();
    mock_button_set(0, true);
    uint32_t ev = 0;
    for (int i = 0; i < 10; i++) ev |= buttons_poll();   /* held briefly */
    mock_button_set(0, false);
    for (int i = 0; i < 5; i++) ev |= buttons_poll();

    CHECK((ev & BUTTON1_EVENT_BIT) != 0, "short press fires press event");
    CHECK((ev & BUTTON1_LONG_EVENT_BIT) == 0, "short press fires no long event");
}

/* A long press is re-armed after release: a second long hold fires again. */
static void test_longpress_rearms_after_release(void)
{
    mock_buttons_reset();
    buttons_init();

    mock_button_set(0, true);
    uint32_t first = 0;
    for (unsigned i = 0; i < BUTTON_LONGPRESS_TICKS + 10; i++) first |= buttons_poll();
    CHECK(first & BUTTON1_LONG_EVENT_BIT, "first long press fires");

    mock_button_set(0, false);
    for (int i = 0; i < 5; i++) buttons_poll();          /* release */

    mock_button_set(0, true);
    uint32_t second = 0;
    for (unsigned i = 0; i < BUTTON_LONGPRESS_TICKS + 10; i++) second |= buttons_poll();
    CHECK(second & BUTTON1_LONG_EVENT_BIT, "long press re-arms after release");
}

/* The BOOT button reports its own long-press bit, independent of the others. */
static void test_boot_longpress(void)
{
    mock_buttons_reset();
    buttons_init();
    mock_button_set(HAL_BUTTON_INDEX_BOOT, true);

    uint32_t seen = 0;
    for (unsigned i = 0; i < BUTTON_LONGPRESS_TICKS + 10; i++) seen |= buttons_poll();

    CHECK((seen & BUTTON_BOOT_LONG_EVENT_BIT) != 0, "BOOT long press fires its bit");
    CHECK((seen & BUTTON1_LONG_EVENT_BIT) == 0, "BUT1 not triggered by BOOT");
    CHECK((seen & BUTTON2_LONG_EVENT_BIT) == 0, "BUT2 not triggered by BOOT");
}

int main(void)
{
    printf("test_buttons\n");
    RUN(test_no_press);
    RUN(test_debounce_press);
    RUN(test_hold_no_retrigger);
    RUN(test_release_then_repress);
    RUN(test_bounce_rejected);
    RUN(test_two_buttons_independent);
    RUN(test_longpress_fires_once);
    RUN(test_short_press_no_long);
    RUN(test_longpress_rearms_after_release);
    RUN(test_boot_longpress);
    return SUMMARY();
}
