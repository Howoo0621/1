#include "control_protection.h"
#include "app_config.h"
#include "system_state.h"

static uint32_t s_lastCmdMs = 0U;
static uint32_t s_overCurrentMs = 0U;
static uint32_t s_stallMs = 0U;
static uint16_t s_prevAngle = 0U;
static uint8_t s_hasPrevAngle = 0U;
static uint8_t s_overCurrent = 0U;
static uint8_t s_stall = 0U;
static uint8_t s_cmdTimeout = 0U;

void ControlProtectionInit(void)
{
    s_lastCmdMs = 0U;
    s_overCurrentMs = 0U;
    s_stallMs = 0U;
    s_prevAngle = 0U;
    s_hasPrevAngle = 0U;
    s_overCurrent = 0U;
    s_stall = 0U;
    s_cmdTimeout = 0U;
}

void ControlProtectionSetCommandTimestamp(uint32_t nowMs)
{
    s_lastCmdMs = nowMs;
    s_cmdTimeout = 0U;
}

void ControlProtectionClear(void)
{
    s_overCurrentMs = 0U;
    s_stallMs = 0U;
    s_overCurrent = 0U;
    s_stall = 0U;
}

void ControlProtectionUpdate(uint16_t currentMa, uint16_t angleDeg)
{
    uint32_t nowMs = SystemStateGetUptimeMs();

    if ((nowMs - s_lastCmdMs) > DEFAULT_TIMEOUT_MS)
    {
        s_cmdTimeout = 1U;
    }

    if (currentMa >= OVERCURRENT_LIMIT_MA)
    {
        s_overCurrentMs += CONTROL_LOOP_MS;
        if (s_overCurrentMs >= OVERCURRENT_TRIP_MS)
        {
            s_overCurrent = 1U;
        }
    }
    else
    {
        s_overCurrentMs = 0U;
        s_overCurrent = 0U;
    }

    if (currentMa >= STALL_CURRENT_LIMIT_MA)
    {
        if (s_hasPrevAngle != 0U)
        {
            if (angleDeg == s_prevAngle)
            {
                s_stallMs += CONTROL_LOOP_MS;
                if (s_stallMs >= STALL_CURRENT_TRIP_MS)
                {
                    s_stall = 1U;
                }
            }
            else
            {
                s_stallMs = 0U;
                s_stall = 0U;
            }
        }
        s_hasPrevAngle = 1U;
    }
    else
    {
        s_stallMs = 0U;
        s_stall = 0U;
    }

    s_prevAngle = angleDeg;
}

uint8_t ControlProtectionIsOverCurrent(void)
{
    return s_overCurrent;
}

uint8_t ControlProtectionIsStall(void)
{
    return s_stall;
}

uint8_t ControlProtectionIsCommandTimeout(void)
{
    return s_cmdTimeout;
}
