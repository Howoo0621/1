/*
 * Host unit test for the current-based stall protection and its RECOVERY
 * behaviour (control_protection.c).
 *
 * Pins the four behaviours the firmware relies on:
 *   1. a true jam (>=0.8 A, no net shaft headway) trips in STALL_CURRENT_TRIP_MS,
 *   2. a slow-but-moving shaft (re-anchoring every >=0.2 deg) never trips,
 *   3. RECOVERY: a new motion command (ControlProtectionOnMotionCommand) drops
 *      the stale window and grants STALL_RECOVERY_GRACE_MS of anchored grace,
 *      so a node that stopped on a stall fault always accepts the next command
 *      — while a jam that persists still trips after the grace ends,
 *   4. the loosening is motion-command-only: query/estop traffic
 *      (SetCommandTimestamp) does not reset a window in progress, and the
 *      overcurrent limit keeps tripping straight through the grace.
 *
 * Build & run:  make -C tests/host/motor
 */
#include "control_protection.h"
#include "app_config.h"

#include <stdio.h>
#include <stdint.h>

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

/* ------------------------------------------------------------------ */
/* Mock of system_state.c: controllable uptime clock                   */
/* ------------------------------------------------------------------ */
static uint32_t g_now_ms = 0U;

uint32_t SystemStateGetUptimeMs(void) { return g_now_ms; }

/* Run n control-loop cycles at a fixed current/angle, advancing the clock the
 * way the 10 ms loop in main.c does. */
static void step(uint16_t currentMa, uint16_t angleCentiDeg, int n)
{
    for (int i = 0; i < n; i++)
    {
        g_now_ms += CONTROL_LOOP_MS;
        ControlProtectionUpdate(currentMa, angleCentiDeg);
    }
}

#define TRIP_CYCLES  ((int)(STALL_CURRENT_TRIP_MS / CONTROL_LOOP_MS))   /* 50  */
#define GRACE_CYCLES ((int)(STALL_RECOVERY_GRACE_MS / CONTROL_LOOP_MS)) /* 30  */
#define OC_CYCLES    ((int)(OVERCURRENT_TRIP_MS / CONTROL_LOOP_MS))     /* 20  */

/* Fresh detector with the post-boot grace burnt off (idle at low current). */
static void reset_idle(uint16_t angleCentiDeg)
{
    ControlProtectionInit();
    ControlProtectionSetCommandTimestamp(g_now_ms);
    step(0U, angleCentiDeg, GRACE_CYCLES + 1);
}

/* ------------------------------------------------------------------ */
/* 1. A true jam trips in exactly STALL_CURRENT_TRIP_MS                 */
/* ------------------------------------------------------------------ */
static void test_jam_trips(void)
{
    reset_idle(1000U);

    step(850U, 1000U, TRIP_CYCLES - 1);
    CHECK(ControlProtectionIsStall() == 0U, "frozen 490 ms: not yet stalled");
    step(850U, 1000U, 1);
    CHECK(ControlProtectionIsStall() == 1U, "frozen 500 ms at >=0.8 A: stalled");

    /* Sub-threshold jitter around the anchor must not mask the jam. */
    reset_idle(1000U);
    for (int i = 0; i < TRIP_CYCLES; i++)
    {
        step(850U, (i % 2 == 0) ? 1010U : 990U, 1); /* +-0.1 deg < 0.2 deg */
    }
    CHECK(ControlProtectionIsStall() == 1U, "encoder jitter does not mask a jam");
}

/* ------------------------------------------------------------------ */
/* 2. A slow-but-moving shaft never trips                               */
/* ------------------------------------------------------------------ */
static void test_slow_mover_never_trips(void)
{
    uint16_t angle = 1000U;

    reset_idle(angle);

    /* 0.2 deg of headway every 400 ms at near-stall current, for 8 s. */
    for (int burst = 0; burst < 20; burst++)
    {
        step(850U, angle, TRIP_CYCLES - 10);
        angle = (uint16_t)(angle + STALL_CURRENT_PROGRESS_CENTIDEG);
        step(850U, angle, 1);
        CHECK(ControlProtectionIsStall() == 0U, "slow mover stays un-stalled");
    }

    /* Progress mid-window resets the accumulated time, not just the anchor. */
    reset_idle(1000U);
    step(850U, 1000U, TRIP_CYCLES - 10);            /* 400 ms frozen */
    step(850U, 1000U + 25U, 1);                     /* 0.25 deg headway */
    step(850U, 1000U + 25U, TRIP_CYCLES - 1);       /* 490 ms frozen again */
    CHECK(ControlProtectionIsStall() == 0U, "headway restarts the 500 ms window");
}

/* ------------------------------------------------------------------ */
/* 3. RECOVERY: a new motion command re-arms instead of re-tripping     */
/* ------------------------------------------------------------------ */
static void test_motion_command_recovery(void)
{
    reset_idle(1000U);

    /* Jam and trip, then mimic main.c's trip handling: force-fault + Clear,
     * motor stopped so the current falls away. */
    step(850U, 1000U, TRIP_CYCLES);
    CHECK(ControlProtectionIsStall() == 1U, "precondition: jammed and stalled");
    ControlProtectionClear();
    step(0U, 1000U, 10);
    CHECK(ControlProtectionIsStall() == 0U, "stopped motor: stall flag stays clear");

    /* New motion command: break-away draws near-stall current while the shaft
     * has not yet moved. Must NOT re-trip inside the recovery grace. */
    ControlProtectionOnMotionCommand();
    step(850U, 1000U, GRACE_CYCLES);
    CHECK(ControlProtectionIsStall() == 0U, "break-away inside grace: no stall");

    /* The protection is re-armed, not disabled: if the jam persists it trips
     * one full window after the grace. */
    step(850U, 1000U, TRIP_CYCLES - 1);
    CHECK(ControlProtectionIsStall() == 0U, "post-grace window not yet elapsed");
    step(850U, 1000U, 1);
    CHECK(ControlProtectionIsStall() == 1U, "persisting jam still trips after grace");

    /* Same restart, but the motor genuinely breaks free: never trips. */
    ControlProtectionClear();
    step(0U, 1000U, 10);
    ControlProtectionOnMotionCommand();
    uint16_t angle = 1000U;
    for (int burst = 0; burst < 10; burst++)
    {
        step(850U, angle, TRIP_CYCLES - 5);
        angle = (uint16_t)(angle + STALL_CURRENT_PROGRESS_CENTIDEG);
        step(850U, angle, 1);
    }
    CHECK(ControlProtectionIsStall() == 0U, "freed motor completes after recovery");

    /* A command mid-window also re-arms (no stale carry-over into the new move). */
    reset_idle(2000U);
    step(850U, 2000U, TRIP_CYCLES - 5);             /* 450 ms accumulated */
    ControlProtectionOnMotionCommand();
    step(850U, 2000U, GRACE_CYCLES + TRIP_CYCLES - 1);
    CHECK(ControlProtectionIsStall() == 0U, "new command drops the stale window");
}

/* ------------------------------------------------------------------ */
/* 4. Loosening is motion-only; overcurrent is never loosened           */
/* ------------------------------------------------------------------ */
static void test_loosening_is_bounded(void)
{
    /* Query/estop traffic (SetCommandTimestamp) must not reset a stall window
     * in progress — only a real motion command may loosen the protection. */
    reset_idle(1000U);
    step(850U, 1000U, TRIP_CYCLES - 10);
    ControlProtectionSetCommandTimestamp(g_now_ms);
    step(850U, 1000U, 10);
    CHECK(ControlProtectionIsStall() == 1U, "query traffic does not loosen stall");

    /* Overcurrent trips straight through the motion grace. */
    reset_idle(1000U);
    ControlProtectionOnMotionCommand();
    step((uint16_t)(OVERCURRENT_LIMIT_MA + 100U), 1000U, OC_CYCLES);
    CHECK(ControlProtectionIsOverCurrent() == 1U, "overcurrent ignores the grace");
    CHECK(ControlProtectionIsStall() == 0U, "grace still suppresses the stall path");
}

int main(void)
{
    test_jam_trips();
    test_slow_mover_never_trips();
    test_motion_command_recovery();
    test_loosening_is_bounded();

    printf("test_stall_recovery: %d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
