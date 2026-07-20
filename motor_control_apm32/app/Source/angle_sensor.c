/*
 * angle_sensor.c — sensor-independent angle interface.
 *
 * Owns the raw->calibrated-angle mapping, the calibrated travel range, read-
 * error counting and last-reading bookkeeping. All sensor-specific work (bus
 * init, reading a raw count, the counts-per-rev scale) is delegated to the
 * backend selected by ANGLE_SENSOR in board_config.h (see angle_sensor_backend.h).
 */
#include "angle_sensor.h"
#include "angle_sensor_backend.h"
#include "sensor_error.h"
#include "app_config.h"
#include <math.h>

static uint8_t  s_errorCount = 0U;
static uint16_t s_lastRawCount = 0U;
static uint8_t  s_angleMapValid = 0U;
static float    s_rawAtMinDeg = 0.0f;
static float    s_rawAtMaxDeg = 0.0f;
static float    s_mappedMinDeg = 0.0f;
static float    s_mappedMaxDeg = 0.0f;
static float    s_rawSpanDeg = 1.0f;

static float AngleWrapDeg(float angleDeg)
{
    while (angleDeg >= 360.0f)
    {
        angleDeg -= 360.0f;
    }
    while (angleDeg < 0.0f)
    {
        angleDeg += 360.0f;
    }
    return angleDeg;
}

static float AngleSignedDelta(float fromDeg, float toDeg)
{
    float delta = AngleWrapDeg(toDeg) - AngleWrapDeg(fromDeg);
    while (delta > 180.0f)
    {
        delta -= 360.0f;
    }
    while (delta < -180.0f)
    {
        delta += 360.0f;
    }
    return delta;
}

static float AngleMapRawDeg(float rawDeg)
{
    float delta;
    float ratio;
    if (s_angleMapValid == 0U)
    {
        return rawDeg;
    }
    if (s_rawSpanDeg >= 0.0f)
    {
        delta = AngleWrapDeg(rawDeg) - AngleWrapDeg(s_rawAtMinDeg);
        if (delta < 0.0f)
        {
            delta += 360.0f;
        }
    }
    else
    {
        delta = AngleWrapDeg(s_rawAtMinDeg) - AngleWrapDeg(rawDeg);
        if (delta < 0.0f)
        {
            delta += 360.0f;
        }
    }
    if (delta > fabsf(s_rawSpanDeg))
    {
        float overshootFromMax = delta - fabsf(s_rawSpanDeg);
        float overshootFromMin = 360.0f - delta;
        delta = (overshootFromMax <= overshootFromMin) ? fabsf(s_rawSpanDeg) : 0.0f;
    }
    ratio = delta / fabsf(s_rawSpanDeg);
    if (ratio < 0.0f)
    {
        ratio = 0.0f;
    }
    if (ratio > 1.0f)
    {
        ratio = 1.0f;
    }
    return s_mappedMinDeg + ratio * (s_mappedMaxDeg - s_mappedMinDeg);
}

float AngleSensorRawCountToDeg(uint16_t rawCount)
{
    float counts = AngleSensorBackendCountsPerRev();
    if (counts < 1.0f)
    {
        counts = 1.0f;
    }
    return ((float)rawCount * 360.0f) / counts;
}

void AngleSensorInit(void)
{
    AngleSensorBackendInit();
}

uint8_t AngleSensorReadRaw(uint16_t *rawCount)
{
    if ((rawCount == NULL) || (AngleSensorBackendReadRawCount(rawCount) == 0U))
    {
        s_errorCount = SensorErrorCountUpdate(s_errorCount, 0U);
        return 0U;
    }
    s_lastRawCount = *rawCount;
    s_errorCount = SensorErrorCountUpdate(s_errorCount, 1U);
    return 1U;
}

uint8_t AngleSensorReadDeg(float *angleDeg)
{
    uint16_t rawCount = 0U;
    float rawDeg;
    float mappedDeg;
    if ((angleDeg == NULL) || (AngleSensorReadRaw(&rawCount) == 0U))
    {
        return 0U;
    }
    rawDeg = AngleSensorRawCountToDeg(rawCount);
    mappedDeg = AngleMapRawDeg(rawDeg);
    if (mappedDeg < 0.0f)
    {
        mappedDeg = 0.0f;
    }
    if (mappedDeg > 360.0f)
    {
        mappedDeg = 360.0f;
    }
    *angleDeg = mappedDeg;
    return 1U;
}

uint8_t AngleSensorSetMap(float rawAtMinDeg, float rawAtMaxDeg,
                          float mappedMinDeg, float mappedMaxDeg)
{
    float span = AngleSignedDelta(rawAtMinDeg, rawAtMaxDeg);
    if ((fabsf(span) < 1.0f) || ((mappedMaxDeg - mappedMinDeg) < 1.0f))
    {
        s_angleMapValid = 0U;
        return 0U;
    }
    s_rawAtMinDeg = rawAtMinDeg;
    s_rawAtMaxDeg = rawAtMaxDeg;
    s_mappedMinDeg = mappedMinDeg;
    s_mappedMaxDeg = mappedMaxDeg;
    s_rawSpanDeg = span;
    s_angleMapValid = 1U;
    return 1U;
}

void AngleSensorClearMap(void)
{
    s_angleMapValid = 0U;
    s_rawAtMinDeg = 0.0f;
    s_rawAtMaxDeg = 0.0f;
    s_mappedMinDeg = 0.0f;
    s_mappedMaxDeg = 0.0f;
    s_rawSpanDeg = 1.0f;
}

uint8_t AngleSensorMapIsValid(void)
{
    return s_angleMapValid;
}

float AngleSensorCalibMinDeg(void)
{
    return (s_angleMapValid != 0U) ? s_mappedMinDeg : ANGLE_CALIB_MIN_DEG;
}

float AngleSensorCalibMaxDeg(void)
{
    return (s_angleMapValid != 0U) ? s_mappedMaxDeg : ANGLE_CALIB_MAX_DEG;
}

float AngleSensorGetRawAtMinDeg(void)
{
    return s_rawAtMinDeg;
}

float AngleSensorGetRawAtMaxDeg(void)
{
    return s_rawAtMaxDeg;
}

float AngleSensorGetRawSpanDeg(void)
{
    return s_rawSpanDeg;
}

float AngleSensorGetLastRawDeg(void)
{
    return AngleSensorRawCountToDeg(s_lastRawCount);
}

uint8_t AngleSensorGetErrorCount(void)
{
    return s_errorCount;
}

uint16_t AngleSensorGetLastRawCount(void)
{
    return s_lastRawCount;
}

uint8_t AngleSensorDebugIdleLines(void)
{
    return AngleSensorBackendIdleLines();
}

uint8_t AngleSensorDebugProbeAddr(uint8_t addr7)
{
    return AngleSensorBackendProbeAddr(addr7);
}
