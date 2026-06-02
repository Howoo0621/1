#ifndef BOARD_DRIVER_H
#define BOARD_DRIVER_H

#include "apm32f10x.h"

void BoardGpioInit(void);
void BoardCanInit(void);
void BoardPwmInit(void);
void BoardSetMotorPhase(uint8_t phase);
void BoardSetMotorSignedPwm(int16_t pwm);
uint8_t BoardReadFaultPin(void);

#endif /* BOARD_DRIVER_H */
