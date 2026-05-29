#include "adc_service.h"
#include "board_config.h"
#include "apm32f10x_rcm.h"
#include "apm32f10x_gpio.h"
#include "apm32f10x_adc.h"

static uint8_t s_initDone = 0U;

void AdcServiceInit(void)
{
    GPIO_Config_T gpio;
    ADC_Config_T adcCfg;

    RCM_EnableAPB2PeriphClock(RCM_APB2_PERIPH_GPIOA | RCM_APB2_PERIPH_ADC1);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin  = BOARD_IPROPI_GPIO_PIN;
    gpio.mode = GPIO_MODE_ANALOG;
    GPIO_Config(GPIOA, &gpio);

    ADC_ConfigStructInit(&adcCfg);
    adcCfg.mode = ADC_MODE_INDEPENDENT;
    adcCfg.scanConvMode = DISABLE;
    adcCfg.continuosConvMode = DISABLE;
    adcCfg.externalTrigConv = ADC_EXT_TRIG_CONV_None;
    adcCfg.dataAlign = ADC_DATA_ALIGN_RIGHT;
    adcCfg.nbrOfChannel = 1U;
    ADC_Config(ADC1, &adcCfg);
    ADC_ConfigRegularChannel(ADC1, BOARD_IPROPI_ADC_CHANNEL, 1U, ADC_SAMPLETIME_55CYCLES5);
    ADC_Enable(ADC1);
    ADC_StartCalibration(ADC1);
    while (ADC_ReadCalibrationStartFlag(ADC1) != RESET)
    {
    }
    s_initDone = 1U;
}

uint16_t AdcServiceReadIpropiRaw(void)
{
    if (s_initDone == 0U)
    {
        return 0U;
    }

    ADC_EnableSoftwareStartConv(ADC1);
    while (ADC_ReadStatusFlag(ADC1, ADC_FLAG_EOC) == RESET)
    {
    }

    return ADC_ReadConversionValue(ADC1);
}

uint16_t AdcServiceReadMotorCurrentMilliAmp(void)
{
    uint16_t raw = AdcServiceReadIpropiRaw();
    uint32_t millivolt = ((uint32_t)raw * BOARD_IPROPI_VREF_MV) / BOARD_IPROPI_ADC_MAX;
    uint32_t currentUa = (millivolt * 1000U) / BOARD_IPROPI_R_OHM;
    uint32_t motorUa = currentUa * 1000U / BOARD_IPROPI_GAIN_UA;

    return (uint16_t)(motorUa / 1000U);
}
