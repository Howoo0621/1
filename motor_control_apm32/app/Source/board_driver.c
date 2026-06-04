#include "board_driver.h"
#include "board_config.h"
#include "app_config.h"
#include "apm32f10x_gpio.h"
#include "apm32f10x_rcm.h"
#include "apm32f10x_tmr.h"
#include "apm32f10x_can.h"
#include "ota_protocol.h"

/* 16-bit id-list filter entry for a standard-frame CAN id: STID[10:0] sits in
 * bits [15:5]; RTR/IDE/EXID bits stay 0 (data frame, standard id). */
#define CAN_FILTER16_STD(id)  ((uint16_t)((uint16_t)(id) << 5))

static uint16_t s_pwmArr = 0;

void BoardGpioInit(void)
{
    GPIO_Config_T gpio;

    RCM_EnableAPB2PeriphClock(RCM_APB2_PERIPH_GPIOA | RCM_APB2_PERIPH_GPIOB | RCM_APB2_PERIPH_AFIO);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = BOARD_PWM_EN_PIN | BOARD_PWM_PH_PIN | BOARD_LED_PIN;
    gpio.mode  = GPIO_MODE_OUT_PP;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOB, &gpio);
    GPIO_ResetBit(GPIOB, BOARD_PWM_EN_PIN | BOARD_PWM_PH_PIN);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = BOARD_DRV_SLEEP_PIN;
    gpio.mode  = GPIO_MODE_OUT_PP;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOA, &gpio);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin  = BOARD_DRV_FAULT_PIN;
    gpio.mode = GPIO_MODE_IN_PU;
    GPIO_Config(GPIOA, &gpio);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = BOARD_CAN_TX_PIN;
    gpio.mode  = GPIO_MODE_AF_PP;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOA, &gpio);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin  = BOARD_CAN_RX_PIN;
    gpio.mode = GPIO_MODE_IN_FLOATING;
    GPIO_Config(GPIOA, &gpio);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = BOARD_I2C_SCL_PIN | BOARD_I2C_SDA_PIN;
    gpio.mode  = GPIO_MODE_OUT_OD;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOB, &gpio);
    GPIO_SetBit(GPIOB, BOARD_I2C_SCL_PIN | BOARD_I2C_SDA_PIN);
}

void BoardCanInit(void)
{
    CAN_Config_T canCfg;
    CAN_FilterConfig_T filterCfg;

    RCM_EnableAPB1PeriphClock(RCM_APB1_PERIPH_CAN1);

    /* 50 kbps from PCLK1 = 36 MHz: 36e6 / (45 * (1 + 13 + 2)) = 50000. */
    CAN_ConfigStructInit(&canCfg);
    canCfg.mode = CAN_MODE_NORMAL;
    canCfg.syncJumpWidth = CAN_SJW_1;
    canCfg.timeSegment1 = CAN_TIME_SEGMENT1_13;
    canCfg.timeSegment2 = CAN_TIME_SEGMENT2_2;
    canCfg.prescaler = 45U;
    CAN_Config(CAN1, &canCfg);

    /* Accept only master-originated frames. The bus also carries every other
     * slave's feedback/event/ENUM_ACK traffic; with an accept-all filter a
     * broadcast burst (e.g. ESTOP + CONFIG-CALIBRATE behind an enum POLL)
     * plus the peers' replies overflows the 3-deep RX FIFO and drops the
     * command on some nodes. 16-bit id-list mode: four exact ids per bank
     * (FBANK1 = maskIdLow:idLow, FBANK2 = maskIdHigh:idHigh). */
    filterCfg.filterNumber = 0U;
    filterCfg.filterMode = CAN_FILTER_MODE_IDLIST;
    filterCfg.filterScale = CAN_FILTER_SCALE_16BIT;
    filterCfg.filterFIFO = CAN_FILTER_FIFO_0;
    filterCfg.filterIdLow = CAN_FILTER16_STD(MASTER_CAN_ID);
    filterCfg.filterMaskIdLow = CAN_FILTER16_STD(OTA_CAN_ID_REQ);
    filterCfg.filterIdHigh = CAN_FILTER16_STD(CAN_STD_ID_ENUM_OFFER);
    filterCfg.filterMaskIdHigh = CAN_FILTER16_STD(CAN_STD_ID_ENUM_ASSIGN);
    filterCfg.filterActivation = ENABLE;
    CAN_ConfigFilter(CAN1, &filterCfg);

    filterCfg.filterNumber = 1U;
    filterCfg.filterIdLow = CAN_FILTER16_STD(CAN_STD_ID_ENUM_POLL);
    filterCfg.filterMaskIdLow = CAN_FILTER16_STD(CAN_STD_ID_ENUM_POLL);
    filterCfg.filterIdHigh = CAN_FILTER16_STD(CAN_STD_ID_ENUM_POLL);
    filterCfg.filterMaskIdHigh = CAN_FILTER16_STD(CAN_STD_ID_ENUM_POLL);
    CAN_ConfigFilter(CAN1, &filterCfg);
}

void BoardPwmInit(void)
{
    TMR_BaseConfig_T baseCfg;
    TMR_OCConfig_T ocCfg;
    GPIO_Config_T gpio;

    RCM_EnableAPB1PeriphClock(RCM_APB1_PERIPH_TMR3);
    RCM_EnableAPB2PeriphClock(RCM_APB2_PERIPH_GPIOB | RCM_APB2_PERIPH_AFIO);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = BOARD_PWM_EN_PIN;
    gpio.mode  = GPIO_MODE_AF_PP;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOB, &gpio);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = BOARD_PWM_PH_PIN;
    gpio.mode  = GPIO_MODE_OUT_PP;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOB, &gpio);
    GPIO_ResetBit(GPIOB, BOARD_PWM_PH_PIN);

    TMR_ConfigTimeBaseStructInit(&baseCfg);
    baseCfg.clockDivision = TMR_CLOCK_DIV_1;
    baseCfg.countMode = TMR_COUNTER_MODE_UP;
    baseCfg.period = 1000U - 1U;
    baseCfg.division = (uint16_t)((72000000U / (BOARD_PWM_FREQUENCY_HZ * 1000U)) - 1U);
    baseCfg.repetitionCounter = 0U;
    TMR_ConfigTimeBase(TMR3, &baseCfg);

    TMR_ConfigOCStructInit(&ocCfg);
    ocCfg.mode = TMR_OC_MODE_PWM1;
    ocCfg.outputState = TMR_OC_STATE_ENABLE;
    ocCfg.polarity = TMR_OC_POLARITY_HIGH;
    TMR_ConfigOC4(TMR3, &ocCfg);
    TMR_ConfigCompare4(TMR3, 0U);
    TMR_ConfigOC4Preload(TMR3, TMR_OC_PRELOAD_ENABLE);
    TMR_EnablePWMOutputs(TMR3);
    TMR_Enable(TMR3);

    s_pwmArr = 1000U - 1U;
}

void BoardSetMotorPhase(uint8_t phase)
{
    if (phase != 0U)
    {
        GPIO_SetBit(GPIOB, BOARD_PWM_PH_PIN);
    }
    else
    {
        GPIO_ResetBit(GPIOB, BOARD_PWM_PH_PIN);
    }
}

static void BoardSetMotorDuty(uint16_t duty)
{
    uint32_t compare;

    if (duty > PWM_SPEED_LIMIT)
    {
        duty = PWM_SPEED_LIMIT;
    }

    compare = ((uint32_t)duty * (uint32_t)s_pwmArr) / (uint32_t)PWM_SPEED_LIMIT;
    if (compare > s_pwmArr)
    {
        compare = s_pwmArr;
    }

    TMR_ConfigCompare4(TMR3, (uint16_t)compare);
}

void BoardSetMotorSignedPwm(int16_t pwm)
{
    uint16_t duty;

    if (pwm == 0)
    {
        BoardSetMotorDuty(0U);
        return;
    }

    if (pwm < 0)
    {
        BoardSetMotorPhase(1U);
        duty = -pwm;
    }
    else
    {
        BoardSetMotorPhase(0U);
        duty = pwm;
    }

    BoardSetMotorDuty(duty);
}

uint8_t BoardReadFaultPin(void)
{
    return (GPIO_ReadInputBit(GPIOA, BOARD_DRV_FAULT_PIN) == 0U) ? 1U : 0U;
}
