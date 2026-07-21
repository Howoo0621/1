#ifndef SENSOR_MT6701_H
#define SENSOR_MT6701_H

#if defined(SENSOR_KTH5502) && defined(MT6701)
#error "SENSOR_KTH5502 and MT6701 are mutually exclusive"
#endif
#if !defined(SENSOR_KTH5502) && !defined(MT6701)
#error "Define exactly one sensor driver: SENSOR_KTH5502 or MT6701"
#endif

#include "apm32f10x.h"

#define SENSOR_ANGLE_MODE_NONE 0U
#define SENSOR_ANGLE_MODE_TWO_POINT 1U
#define SENSOR_ANGLE_MODE_ZERO_NATIVE 2U

void Mt6701Init(void);
uint8_t Mt6701ReadAngleRaw(uint16_t *rawAngle);
uint8_t Mt6701ReadAngleDeg(float *angleDeg);
uint8_t Mt6701SetAngleMap(float rawAtMinDeg, float rawAtMaxDeg,
                          float mappedMinDeg, float mappedMaxDeg);
uint8_t Mt6701SetZeroOffset(uint16_t zeroRaw, int8_t rawDirection);
void Mt6701ClearAngleMap(void);
uint8_t Mt6701AngleMapIsValid(void);
uint8_t Mt6701GetAngleMode(void);
uint16_t Mt6701GetZeroRawCount(void);
int8_t Mt6701GetRawDirection(void);
int32_t Mt6701GetZeroDeltaCount(void);
float Mt6701GetRawAtMinDeg(void);
float Mt6701GetRawAtMaxDeg(void);
float Mt6701GetRawSpanDeg(void);
float Mt6701GetLastRawDeg(void);
uint8_t Mt6701GetErrorCount(void);
uint16_t Mt6701GetLastRawCount(void);
uint16_t Mt6701GetLastMagnitude(void);
uint8_t Mt6701GetLastStatus(void);
uint8_t Mt6701GetLastCrcOk(void);
uint8_t Mt6701GetLastReadOk(void);

/* ---- Bring-up diagnostics (used by the MT6701_DIAG build) ---- */

/* Sample the configured software-I2C idle levels. bit0 = SDA, bit1 = SCL.
 * A healthy bus with pull-ups reads both = 1. */
uint8_t Mt6701DebugIdleLines(void);

/* 7-bit I2C address probe: START, write (addr7<<1)|W, sample the ACK, STOP.
 * Returns 1 if the address ACKed. NOTE: if SDA is stuck low every address
 * "ACKs" (false) — that all-addresses-ACK result itself diagnoses a stuck bus. */
uint8_t Mt6701DebugProbeAddr(uint8_t addr7);

/* Public wrapper to read one register (returns 1 on success). */
uint8_t Mt6701DebugReadReg(uint8_t reg, uint8_t *value);

#endif /* SENSOR_MT6701_H */
