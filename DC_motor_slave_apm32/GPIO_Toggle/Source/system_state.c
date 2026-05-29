#include "system_state.h"

static volatile SystemState_t s_state = SYSTEM_STATE_IDLE;
static volatile uint32_t s_uptimeMs = 0U;
static SystemMonitor_t s_monitor;

void SystemStateInit(void)
{
    s_state = SYSTEM_STATE_IDLE;
    s_uptimeMs = 0U;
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
    return s_uptimeMs;
}

void SystemStateTickMs(void)
{
    ++s_uptimeMs;
}

void SystemMonitorInit(void)
{
    SystemStateInit();
}

void SystemMonitorKickCommand(void)
{
    s_monitor.lastCommandMs = s_uptimeMs;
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
    return ((uint32_t)(s_uptimeMs - s_monitor.lastReportMs) >= s_monitor.reportPeriodMs) ? 1U : 0U;
}

void SystemMonitorMarkReported(void)
{
    s_monitor.lastReportMs = s_uptimeMs;
}

uint8_t SystemMonitorCheckTimeout(void)
{
    return ((SystemStateGet() == SYSTEM_STATE_RUNNING) &&
            ((uint32_t)(s_uptimeMs - s_monitor.lastCommandMs) >= s_monitor.controlTimeoutMs)) ? 1U : 0U;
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
