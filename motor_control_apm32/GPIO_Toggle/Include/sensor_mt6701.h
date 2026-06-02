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
float Mt6701GetRawAtMinDeg(void);
float Mt6701GetRawAtMaxDeg(void);
float Mt6701GetRawSpanDeg(void);
float Mt6701GetLastRawDeg(void);
uint8_t Mt6701GetErrorCount(void);
uint16_t Mt6701GetLastRawCount(void);

#endif /* SENSOR_MT6701_H */
