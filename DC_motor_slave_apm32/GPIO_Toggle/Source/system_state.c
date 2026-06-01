#include "system_state.h"
#include "system_tick.h"

static volatile SystemState_t s_state = SYSTEM_STATE_IDLE;
static SystemMonitor_t s_monitor;

void SystemStateInit(void)
{
    s_state = SYSTEM_STATE_IDLE;
    s_monitor.lastCommandMs = 0U;
    s_monitor.lastReportMs = 0U;
    s_monitor.overCurrentMs = 0U;
    s_monitor.stallMs = 0U;
    s_monitor.currentLimitMa = 1000U;
    s_monitor.stallLimitMa = 800U;
    s_monitor.controlTimeoutMs = 6000U;
    s_monitor.reportPeriodMs = 100U;
}

SystemState_t SystemStateGet(void)
{
    return s_state;
}

void SystemStateSet(SystemState_t state)
{
    s_state = state;
}

uint32_t SystemStateGetUptimeMs(void)
{
    /* Uptime is sourced from the 1 kHz SysTick counter so it tracks real
     * wall-clock milliseconds regardless of the control-loop period. */
    return SystemTickGetMs();
}

void SystemStateTickMs(void)
{
    /* Deprecated no-op: uptime is now derived from SysTick (see
     * SystemStateGetUptimeMs). Kept so existing call sites stay valid. */
}

void SystemMonitorInit(void)
{
    SystemStateInit();
}

void SystemMonitorKickCommand(void)
{
    s_monitor.lastCommandMs = SystemTickGetMs();
}

void SystemMonitorSetLimits(uint16_t currentLimitMa, uint16_t stallLimitMa, uint16_t timeoutMs, uint16_t reportMs)
{
    s_monitor.currentLimitMa = currentLimitMa;
    s_monitor.stallLimitMa = stallLimitMa;
    s_monitor.controlTimeoutMs = timeoutMs;
    s_monitor.reportPeriodMs = reportMs;
}

uint8_t SystemMonitorShouldReport(void)
{
    return ((uint32_t)(SystemTickGetMs() - s_monitor.lastReportMs) >= s_monitor.reportPeriodMs) ? 1U : 0U;
}

void SystemMonitorMarkReported(void)
{
    s_monitor.lastReportMs = SystemTickGetMs();
}

uint8_t SystemMonitorCheckTimeout(void)
{
    return ((SystemStateGet() == SYSTEM_STATE_RUNNING) &&
            ((uint32_t)(SystemTickGetMs() - s_monitor.lastCommandMs) >= s_monitor.controlTimeoutMs)) ? 1U : 0U;
}

uint8_t SystemMonitorUpdateProtection(uint16_t currentMa)
{
    if (currentMa >= s_monitor.currentLimitMa)
    {
        s_monitor.overCurrentMs++;
    }
    else
    {
        s_monitor.overCurrentMs = 0U;
    }

    if (currentMa >= s_monitor.stallLimitMa)
    {
        s_monitor.stallMs++;
    }
    else
    {
        s_monitor.stallMs = 0U;
    }

    if (s_monitor.overCurrentMs >= 200U)
    {
        return 1U;
    }

    if (s_monitor.stallMs >= 500U)
    {
        return 2U;
    }

    return 0U;
}
