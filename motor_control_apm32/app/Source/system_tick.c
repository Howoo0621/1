#include "system_tick.h"

static volatile uint32_t s_ms = 0U;

void SysTick_Handler(void)
{
    ++s_ms;
}

void SystemTickInit(void)
{
    s_ms = 0U;
    (void)SysTick_Config(SystemCoreClock / 1000U);
}

uint32_t SystemTickGetMs(void)
{
    return s_ms;
}

void SystemTickDelayMs(uint32_t ms)
{
    uint32_t start = s_ms;

    while ((s_ms - start) < ms)
    {
    }
}
