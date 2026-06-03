/*
 * sensor_error.c — hardware-independent MT6701 sensor-error decision logic.
 * See sensor_error.h. Kept free of MCU/CAN headers so tests/host_sensor/ can
 * compile and drive it natively.
 */
#include "sensor_error.h"
#include <math.h>

uint8_t SensorErrorCountUpdate(uint8_t count, uint8_t read_ok)
{
    if (read_ok != 0U)
    {
        return 0U;                       /* success clears the failure run */
    }
    if (count < 255U)
    {
        count++;                         /* saturate rather than wrap to 0 */
    }
    return count;
}

bool SensorErrorReportUpdate(uint8_t count, uint8_t threshold, bool *reported)
{
    if (count >= threshold)
    {
        if (!*reported)
        {
            *reported = true;            /* latch: report once per episode */
            return true;
        }
        return false;
    }

    if ((count == 0U) && *reported)
    {
        *reported = false;               /* fully recovered: re-arm */
    }
    return false;
}

bool SensorErrorAngleIsValid(uint8_t read_ok, float angle)
{
    return (read_ok != 0U) && isfinite(angle);
}
