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

int main(void)
{
    printf("test_buttons\n");
    RUN(test_no_press);
    RUN(test_debounce_press);
    RUN(test_hold_no_retrigger);
    RUN(test_release_then_repress);
    RUN(test_bounce_rejected);
    RUN(test_two_buttons_independent);
    return SUMMARY();
}
