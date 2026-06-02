#ifndef SYSTEM_TICK_H
#define SYSTEM_TICK_H

#include "apm32f10x.h"

void SystemTickInit(void);
uint32_t SystemTickGetMs(void);
void SystemTickDelayMs(uint32_t ms);

#endif /* SYSTEM_TICK_H */
