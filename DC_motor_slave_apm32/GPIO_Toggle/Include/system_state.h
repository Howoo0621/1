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

void SystemStateInit(void);
SystemState_t SystemStateGet(void);
void SystemStateSet(SystemState_t state);
uint32_t SystemStateGetUptimeMs(void);

#endif /* SYSTEM_STATE_H */
