#ifndef SENSOR_MT6701_H
#define SENSOR_MT6701_H

#include "apm32f10x.h"

void Mt6701Init(void);
uint8_t Mt6701ReadAngleRaw(uint16_t *rawAngle);
uint8_t Mt6701ReadAngleDeg(float *angleDeg);
uint8_t Mt6701SetAngleMap(float rawAtMinDeg, float rawAtMaxDeg,
                          float mappedMinDeg, float mappedMaxDeg);
void Mt6701ClearAngleMap(void);
uint8_t Mt6701AngleMapIsValid(void);
float Mt6701CalibMinDeg(void);
float Mt6701CalibMaxDeg(void);
float Mt6701GetRawAtMinDeg(void);
float Mt6701GetRawAtMaxDeg(void);
float Mt6701GetRawSpanDeg(void);
float Mt6701GetLastRawDeg(void);
uint8_t Mt6701GetErrorCount(void);
uint16_t Mt6701GetLastRawCount(void);

/* ---- Bring-up diagnostics (used by the MT6701_DIAG build) ---- */

/* Sample the hardware I2C idle levels. bit0 = SDA (PB11), bit1 = SCL (PB10).
 * A healthy bus with pull-ups reads both = 1. */
uint8_t Mt6701DebugIdleLines(void);

/* 7-bit I2C address probe: START, write (addr7<<1)|W, sample the ACK, STOP.
 * Returns 1 if the address ACKed. NOTE: if SDA is stuck low every address
 * "ACKs" (false) — that all-addresses-ACK result itself diagnoses a stuck bus. */
uint8_t Mt6701DebugProbeAddr(uint8_t addr7);

/* Public wrapper to read one register (returns 1 on success). */
uint8_t Mt6701DebugReadReg(uint8_t reg, uint8_t *value);

#endif /* SENSOR_MT6701_H */
