#ifndef CONTROL_PROTECTION_H
#define CONTROL_PROTECTION_H

#include "apm32f10x.h"
#include "system_state.h"

void ControlProtectionInit(void);
void ControlProtectionSetCommandTimestamp(uint32_t nowMs);
void ControlProtectionOnMotionCommand(void);
void ControlProtectionUpdate(uint16_t currentMa, uint16_t angleDeg);
void ControlProtectionClear(void);
uint8_t ControlProtectionIsOverCurrent(void);
uint8_t ControlProtectionIsStall(void);
uint8_t ControlProtectionIsCommandTimeout(void);

#endif /* CONTROL_PROTECTION_H */
