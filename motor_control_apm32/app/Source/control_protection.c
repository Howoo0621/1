#include "control_protection.h"
#include "app_config.h"
#include "system_state.h"

static uint32_t s_lastCmdMs = 0U;
static uint32_t s_overCurrentMs = 0U;
static uint8_t s_overCurrent = 0U;
static uint8_t s_cmdTimeout = 0U;

void ControlProtectionInit(void)
{
    s_lastCmdMs = 0U;
    s_overCurrentMs = 0U;
    s_overCurrent = 0U;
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
    s_overCurrent = 0U;
}

void ControlProtectionUpdate(uint16_t currentMa, uint16_t angleDeg)
{
    uint32_t nowMs = SystemStateGetUptimeMs();

    (void)angleDeg;

    if ((nowMs - s_lastCmdMs) > DEFAULT_TIMEOUT_MS)
    {
        s_cmdTimeout = 1U;
    }

    /* Loaded running current overlaps locked-rotor current on this motor, so
     * current cannot reliably identify a stall. Keep only the hard electrical
     * overcurrent backstop; directional motion stall detection lives in the
     * motor controller. */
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
}

uint8_t ControlProtectionIsOverCurrent(void)
{
    return s_overCurrent;
}

uint8_t ControlProtectionIsStall(void)
{
    /* Kept for TEST_BUILD status compatibility. */
    return 0U;
}

uint8_t ControlProtectionIsCommandTimeout(void)
{
    return s_cmdTimeout;
}
