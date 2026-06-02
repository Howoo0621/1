#ifndef ADC_SERVICE_H
#define ADC_SERVICE_H

#include "apm32f10x.h"

void AdcServiceInit(void);
uint16_t AdcServiceReadIpropiRaw(void);
uint16_t AdcServiceReadMotorCurrentMilliAmp(void);

#endif /* ADC_SERVICE_H */
