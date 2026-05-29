#ifndef SYSTEM_STATE_H
#define SYSTEM_STATE_H

#include "apm32f10x.h"

typedef enum
{
    SYSTEM_STATE_IDLE = 0,
    SYSTEM_STATE_RUNNING,
    SYSTEM_STATE_FAULT,
    SYSTEM_STATE_STOPPED
} SystemState_t;

typedef struct
{
    uint32_t lastCommandMs;
    uint32_t lastReportMs;
    uint32_t overCurrentMs;
    uint32_t stallMs;
    uint16_t currentLimitMa;
    uint16_t stallLimitMa;
    uint16_t controlTimeoutMs;
    uint16_t reportPeriodMs;
} SystemMonitor_t;

void SystemStateInit(void);
SystemState_t SystemStateGet(void);
void SystemStateSet(SystemState_t state);
uint32_t SystemStateGetUptimeMs(void);
void SystemStateTickMs(void);

void SystemMonitorInit(void);
void SystemMonitorKickCommand(void);
void SystemMonitorSetLimits(uint16_t currentLimitMa, uint16_t stallLimitMa, uint16_t timeoutMs, uint16_t reportMs);
uint8_t SystemMonitorShouldReport(void);
void SystemMonitorMarkReported(void);
uint8_t SystemMonitorCheckTimeout(void);
uint8_t SystemMonitorUpdateProtection(uint16_t currentMa);

#endif /* SYSTEM_STATE_H */
