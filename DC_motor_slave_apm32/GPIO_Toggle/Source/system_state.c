#include "system_state.h"
#include "system_tick.h"

static volatile SystemState_t s_state = SYSTEM_STATE_IDLE;

void SystemStateInit(void)
{
    s_state = SYSTEM_STATE_IDLE;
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
    /* Real wall-clock milliseconds from the 1 kHz SysTick counter. */
    return SystemTickGetMs();
}
