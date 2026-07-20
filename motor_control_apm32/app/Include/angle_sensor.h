#ifndef ANGLE_SENSOR_H
#define ANGLE_SENSOR_H

#include <stdint.h>

/*
 * Angle-sensor interface (hall-effect absolute encoder adapter).
 *
 * The rest of the firmware talks only to this interface; the concrete sensor is
 * selected at compile time via ANGLE_SENSOR in board_config.h and provided by a
 * backend driver (sensor_mt6701.c, sensor_kth5502.c, ...). Switching sensors is
 * a one-line config change — no consumer code changes.
 *
 * This layer owns everything that is sensor-INDEPENDENT: the raw-angle ->
 * calibrated-angle mapping, the calibrated travel range, read-error counting,
 * and last-reading bookkeeping. The backend owns only the sensor-SPECIFIC bits:
 * bus init, reading a raw count, and the counts-per-revolution scale.
 */

/* Bring up the selected sensor (bus + device init). */
void AngleSensorInit(void);

/* Read the raw angle count (device-native units, 0 .. counts_per_rev-1).
 * Returns 1 on success, 0 on a read/bus failure (also bumps the error count). */
uint8_t AngleSensorReadRaw(uint16_t *rawCount);

/* Read the calibrated angle in degrees (raw -> degrees -> calibration map,
 * clamped to [0,360]). Returns 1 on success, 0 on failure. */
uint8_t AngleSensorReadDeg(float *angleDeg);

/* Convert a raw sensor count to raw degrees (0..360) using the active backend's
 * counts-per-revolution. Use this instead of a hard-coded full-scale so
 * calibration and diagnostics stay correct across sensors of different bit-width. */
float AngleSensorRawCountToDeg(uint16_t rawCount);

/* Install the calibration map: the raw angles measured at the two mechanical
 * limits and the logical degrees they map to. Returns 1 if accepted. */
uint8_t AngleSensorSetMap(float rawAtMinDeg, float rawAtMaxDeg,
                          float mappedMinDeg, float mappedMaxDeg);
void    AngleSensorClearMap(void);
uint8_t AngleSensorMapIsValid(void);

/* Calibrated logical travel range; before a valid map exists these fall back to
 * the compile-time ANGLE_CALIB_* defaults so the node stays drivable. */
float AngleSensorCalibMinDeg(void);
float AngleSensorCalibMaxDeg(void);

float    AngleSensorGetRawAtMinDeg(void);
float    AngleSensorGetRawAtMaxDeg(void);
float    AngleSensorGetRawSpanDeg(void);
float    AngleSensorGetLastRawDeg(void);
uint8_t  AngleSensorGetErrorCount(void);
uint16_t AngleSensorGetLastRawCount(void);

/* ---- Bring-up diagnostics (used by the *_DIAG build) ------------------- */

/* Sample the hardware I2C idle levels. bit0 = SDA, bit1 = SCL. A healthy bus
 * with pull-ups reads both = 1. */
uint8_t AngleSensorDebugIdleLines(void);

/* 7-bit I2C address probe: returns 1 if the address ACKed. */
uint8_t AngleSensorDebugProbeAddr(uint8_t addr7);

#endif /* ANGLE_SENSOR_H */
