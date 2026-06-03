/*
 * Host unit test for the MT6701 sensor-error decision logic (sensor_error.c).
 *
 * Compiles the pure rules natively and forces "I2C read failure" / "read ok"
 * sequences to assert the three behaviours the firmware relies on:
 *   1. the consecutive-failure counter (increment on fail, reset on any
 *      success, saturate at 255),
 *   2. the hysteretic CAN SENSOR_ERROR report (fires once per episode at the
 *      threshold, re-arms only after a full recovery to 0), and
 *   3. the motion-safety angle-validity gate that trips MOTOR_FAULT_SENSOR.
 *
 * These are the exact functions sensor_mt6701.c / main.c / motor_controller.c
 * call, so this test pins the real firmware behaviour.
 *
 * Build & run:  make -C motor_control_apm32/tests/host_sensor
 */
#include "sensor_error.h"

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <math.h>

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

/* The firmware threshold (app_config.h SENSOR_ERROR_THRESHOLD). Kept local so
 * the test does not drag in the MCU headers app_config.h pulls in elsewhere. */
#define THRESH 3u

/* ------------------------------------------------------------------ */
/* 1. Consecutive-failure counter                                      */
/* ------------------------------------------------------------------ */
static void test_counter(void)
{
    uint8_t c = 0;

    /* Each failure increments. */
    c = SensorErrorCountUpdate(c, 0); CHECK(c == 1, "fail -> 1");
    c = SensorErrorCountUpdate(c, 0); CHECK(c == 2, "fail -> 2");
    c = SensorErrorCountUpdate(c, 0); CHECK(c == 3, "fail -> 3");

    /* A single success clears the whole run (consecutive semantics). */
    c = SensorErrorCountUpdate(c, 1); CHECK(c == 0, "success resets to 0");

    /* Success while already 0 stays 0. */
    c = SensorErrorCountUpdate(c, 1); CHECK(c == 0, "success at 0 stays 0");

    /* Saturates at 255, never wraps to 0 (a wrap would look like recovery). */
    c = 254;
    c = SensorErrorCountUpdate(c, 0); CHECK(c == 255, "254 -> 255");
    c = SensorErrorCountUpdate(c, 0); CHECK(c == 255, "saturates at 255 (no wrap)");
}

/* ------------------------------------------------------------------ */
/* 2. Hysteretic report (edge-triggered, one frame per episode)        */
/* ------------------------------------------------------------------ */
static void test_report(void)
{
    bool reported = false;

    /* Below threshold: never reports, never latches. */
    CHECK(!SensorErrorReportUpdate(0, THRESH, &reported), "count 0: no report");
    CHECK(!SensorErrorReportUpdate(1, THRESH, &reported), "count 1: no report");
    CHECK(!SensorErrorReportUpdate(2, THRESH, &reported) && !reported, "count 2: no report, not latched");

    /* Crossing the threshold reports exactly once. */
    CHECK(SensorErrorReportUpdate(3, THRESH, &reported) && reported, "count 3: reports + latches");
    CHECK(!SensorErrorReportUpdate(3, THRESH, &reported), "still failing: no duplicate report");
    CHECK(!SensorErrorReportUpdate(7, THRESH, &reported), "count rising: still no duplicate");

    /* A partial dip (not all the way to 0) must NOT re-arm. */
    CHECK(!SensorErrorReportUpdate(2, THRESH, &reported) && reported, "dip to 2: stays latched");
    CHECK(!SensorErrorReportUpdate(5, THRESH, &reported), "back above thresh: still latched, no report");

    /* Full recovery to 0 re-arms (no frame on the recovery edge). */
    CHECK(!SensorErrorReportUpdate(0, THRESH, &reported) && !reported, "recover to 0: re-arms, no frame");

    /* A fresh episode reports again. */
    CHECK(SensorErrorReportUpdate(3, THRESH, &reported) && reported, "new episode reports again");
}

/* ------------------------------------------------------------------ */
/* 3. Motion-safety angle-validity gate -> MOTOR_FAULT_SENSOR          */
/* ------------------------------------------------------------------ */
static void test_angle_valid(void)
{
    /* Valid only when the read succeeded AND the value is finite. */
    CHECK( SensorErrorAngleIsValid(1, 37.5f),  "ok + finite -> valid");
    CHECK(!SensorErrorAngleIsValid(0, 37.5f),  "read failed -> invalid (would fault)");
    CHECK(!SensorErrorAngleIsValid(1, NAN),    "NaN -> invalid (would fault)");
    CHECK(!SensorErrorAngleIsValid(1, INFINITY), "inf -> invalid (would fault)");
    CHECK(!SensorErrorAngleIsValid(0, NAN),    "failed + NaN -> invalid");
    CHECK( SensorErrorAngleIsValid(1, 0.0f),   "ok + zero -> valid (0 deg is legal)");
}

/* ------------------------------------------------------------------ */
/* 4. End-to-end: a read sequence drives counter + report together     */
/* ------------------------------------------------------------------ */
/* Mirror the firmware: every loop does a read (ok flag), updates the counter,
 * then the report logic runs on the counter. Assert SENSOR_ERROR fires on the
 * 3rd consecutive failure and motion would fault from the first failure. */
static void test_sequence(void)
{
    const uint8_t reads[] = { 1, 1, 0, 0, 0, 0, 1, 0, 0, 0 };
    uint8_t count = 0;
    bool reported = false;
    int frames = 0;
    int motion_faults = 0;

    for (unsigned i = 0; i < sizeof(reads); i++) {
        uint8_t ok = reads[i];
        count = SensorErrorCountUpdate(count, ok);
        if (SensorErrorReportUpdate(count, THRESH, &reported)) {
            frames++;
        }
        /* Motion path: any failed read with the motor moving would fault. */
        if (!SensorErrorAngleIsValid(ok, ok ? 30.0f : 0.0f)) {
            motion_faults++;
        }
    }

    /* reads: ok ok F F F F ok F F F
     * counter:      0  0  1  2  3  4 0 1 2 3  -> two episodes hit threshold 3:
     *   first at index 4 (count 3), second at index 9 (count 3). */
    CHECK(frames == 2, "two SENSOR_ERROR frames over two failure episodes");
    /* Failures at indices 2,3,4,5,7,8,9 = 7 reads where motion would fault. */
    CHECK(motion_faults == 7, "every failed read trips the motion-fault gate");
}

int main(void)
{
    printf("test_sensor_error\n");
    test_counter();
    test_report();
    test_angle_valid();
    test_sequence();
    printf("\nsensor error host tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
