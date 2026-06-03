#ifndef SENSOR_ERROR_H
#define SENSOR_ERROR_H

#include <stdint.h>
#include <stdbool.h>

/*
 * Hardware-independent MT6701 sensor-error decision logic, split out so it can
 * be unit-tested on the host (see tests/host_sensor/). The wire/HAL parts live
 * in sensor_mt6701.c (I2C read), main.c (CAN status report) and
 * motor_controller.c (motion fault); they call these pure helpers so the test
 * exercises the exact rules the firmware runs.
 */

/* Update the consecutive-failure counter for one sensor read.
 *   read_ok != 0 -> read succeeded: counter resets to 0.
 *   read_ok == 0 -> read failed:    counter increments, saturating at 255.
 * "Consecutive" is the key property: any success clears the run. */
uint8_t SensorErrorCountUpdate(uint8_t count, uint8_t read_ok);

/* Edge-triggered, hysteretic decision for the CAN SENSOR_ERROR status frame.
 * Given the current consecutive-failure `count`, the report `threshold`, and
 * whether the current error episode has already been reported (*reported):
 *   - count >= threshold and not yet reported -> latch and return true (send).
 *   - count == 0 after a prior report          -> re-arm (*reported=false).
 *   - anything in between                       -> no change.
 * Returns true exactly once per error episode (when the threshold is first
 * crossed). Updates *reported in place. */
bool SensorErrorReportUpdate(uint8_t count, uint8_t threshold, bool *reported);

/* Motion-safety validity gate: an angle reading may drive closed-loop control
 * only if the read succeeded AND the value is finite (guards against a NaN/inf
 * leaking into the PD loop). A false result must trip MOTOR_FAULT_SENSOR. */
bool SensorErrorAngleIsValid(uint8_t read_ok, float angle);

#endif /* SENSOR_ERROR_H */
