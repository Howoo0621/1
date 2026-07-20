/*
 * sensor_mt6701.c — MT6701 backend for the angle-sensor adapter.
 *
 * MT6701 absolute magnetic encoder over hardware I2C2: 14-bit angle read from
 * registers ANGLE_H (0x03) / ANGLE_L (0x04). Selected when
 * ANGLE_SENSOR == ANGLE_SENSOR_MT6701 (board_config.h). Implements only the
 * backend contract in angle_sensor_backend.h; the raw->calibrated mapping lives
 * in the sensor-independent layer (angle_sensor.c).
 */
#include "board_config.h"

#if ANGLE_SENSOR == ANGLE_SENSOR_MT6701

#include "angle_sensor_backend.h"
#include "apm32f10x_gpio.h"
#include "apm32f10x_i2c.h"
#include "apm32f10x_rcm.h"
#include <stddef.h>

#define MT6701_ANGLE_H         0x03U
#define MT6701_ANGLE_L         0x04U
#define MT6701_I2C_ADDR_WRITE  ((uint8_t)(MT6701_I2C_ADDR << 1U))
#define MT6701_I2C_ADDR_READ   ((uint8_t)((MT6701_I2C_ADDR << 1U) | 0x01U))
#define MT6701_I2C_TIMEOUT     10000U
#define MT6701_COUNTS_PER_REV  16384.0f   /* 14-bit */

static uint8_t s_initDone = 0U;

static uint8_t Mt6701I2cWaitEvent(I2C_EVENT_T event)
{
    uint32_t timeout = MT6701_I2C_TIMEOUT;

    while (I2C_ReadEventStatus(I2C2, event) == ERROR)
    {
        if ((I2C_ReadStatusFlag(I2C2, I2C_FLAG_AE) != RESET) ||
            (I2C_ReadStatusFlag(I2C2, I2C_FLAG_BERR) != RESET) ||
            (I2C_ReadStatusFlag(I2C2, I2C_FLAG_AL) != RESET))
        {
            return 0U;
        }
        if (timeout-- == 0U)
        {
            return 0U;
        }
    }
    return 1U;
}

static uint8_t Mt6701I2cWaitFlag(I2C_FLAG_T flag)
{
    uint32_t timeout = MT6701_I2C_TIMEOUT;

    while (I2C_ReadStatusFlag(I2C2, flag) == RESET)
    {
        if ((I2C_ReadStatusFlag(I2C2, I2C_FLAG_AE) != RESET) ||
            (I2C_ReadStatusFlag(I2C2, I2C_FLAG_BERR) != RESET) ||
            (I2C_ReadStatusFlag(I2C2, I2C_FLAG_AL) != RESET))
        {
            return 0U;
        }
        if (timeout-- == 0U)
        {
            return 0U;
        }
    }
    return 1U;
}

static void Mt6701I2cClearErrors(void)
{
    I2C_ClearStatusFlag(I2C2, I2C_FLAG_AE);
    I2C_ClearStatusFlag(I2C2, I2C_FLAG_BERR);
    I2C_ClearStatusFlag(I2C2, I2C_FLAG_AL);
}

static void Mt6701I2cRecover(void)
{
    I2C_EnableGenerateStop(I2C2);
    Mt6701I2cClearErrors();
}

/* Read ONE register in its own I2C transaction (addr+W, reg, repeated-start,
 * addr+R, read 1 byte, NACK, stop). The two angle bytes are read with two
 * separate calls (see AngleSensorBackendReadRawCount) rather than a burst ON
 * PURPOSE: a burst read would rely on register auto-increment, and if the device
 * does not, the second byte just repeats the first — turning the 14-bit angle
 * into a ~1.4 deg staircase. Addressing each register explicitly avoids that. */
static uint8_t Mt6701ReadReg(uint8_t reg, uint8_t *value)
{
    uint8_t ok = 0U;

    if ((s_initDone == 0U) || (value == NULL))
    {
        return 0U;
    }

    Mt6701I2cClearErrors();

    I2C_EnableGenerateStart(I2C2);
    if (Mt6701I2cWaitEvent(I2C_EVENT_MASTER_MODE_SELECT) == 0U)
    {
        goto done;
    }

    I2C_Tx7BitAddress(I2C2, MT6701_I2C_ADDR_WRITE, I2C_DIRECTION_TX);
    if (Mt6701I2cWaitEvent(I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED) == 0U)
    {
        goto done;
    }

    I2C_TxData(I2C2, reg);
    if (Mt6701I2cWaitEvent(I2C_EVENT_MASTER_BYTE_TRANSMITTED) == 0U)
    {
        goto done;
    }

    I2C_EnableGenerateStart(I2C2);
    if (Mt6701I2cWaitEvent(I2C_EVENT_MASTER_MODE_SELECT) == 0U)
    {
        goto done;
    }

    I2C_DisableAcknowledge(I2C2);
    I2C_Tx7BitAddress(I2C2, MT6701_I2C_ADDR_READ, I2C_DIRECTION_RX);
    if (Mt6701I2cWaitEvent(I2C_EVENT_MASTER_RECEIVER_MODE_SELECTED) == 0U)
    {
        goto done;
    }

    I2C_EnableGenerateStop(I2C2);
    if (Mt6701I2cWaitFlag(I2C_FLAG_RXBNE) == 0U)
    {
        goto done;
    }

    *value = I2C_RxData(I2C2);
    ok = 1U;

done:
    if (ok == 0U)
    {
        Mt6701I2cRecover();
    }
    return ok;
}

void AngleSensorBackendInit(void)
{
    GPIO_Config_T gpio;
    I2C_Config_T i2c;

    RCM_EnableAPB2PeriphClock(RCM_APB2_PERIPH_GPIOB | RCM_APB2_PERIPH_AFIO);
    RCM_EnableAPB1PeriphClock(RCM_APB1_PERIPH_I2C2);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = BOARD_I2C_SCL_PIN | BOARD_I2C_SDA_PIN;
    gpio.mode  = GPIO_MODE_AF_OD;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOB, &gpio);

    I2C_Reset(I2C2);
    I2C_ConfigStructInit(&i2c);
    i2c.clockSpeed = 100000U;
    i2c.mode = I2C_MODE_I2C;
    i2c.dutyCycle = I2C_DUTYCYCLE_2;
    i2c.ownAddress1 = 0U;
    i2c.ack = I2C_ACK_DISABLE;
    i2c.ackAddress = I2C_ACK_ADDRESS_7BIT;
    I2C_Config(I2C2, &i2c);
    I2C_Enable(I2C2);

    s_initDone = 1U;
}

uint8_t AngleSensorBackendReadRawCount(uint16_t *rawCount)
{
    uint8_t hi = 0U;
    uint8_t lo = 0U;

    /* 14-bit angle = ANGLE_H[7:0] (high 8) | ANGLE_L[7:2] (low 6). */
    if ((rawCount == NULL) ||
        (Mt6701ReadReg(MT6701_ANGLE_H, &hi) == 0U) ||
        (Mt6701ReadReg(MT6701_ANGLE_L, &lo) == 0U))
    {
        return 0U;
    }

    *rawCount = (uint16_t)(((uint16_t)hi << 6) | (lo >> 2));
    return 1U;
}

float AngleSensorBackendCountsPerRev(void)
{
    return MT6701_COUNTS_PER_REV;
}

uint8_t AngleSensorBackendIdleLines(void)
{
    uint8_t v = 0U;

    if (GPIO_ReadInputBit(GPIOB, BOARD_I2C_SDA_PIN) != 0U) { v |= 0x01U; }
    if (GPIO_ReadInputBit(GPIOB, BOARD_I2C_SCL_PIN) != 0U) { v |= 0x02U; }
    return v;
}

uint8_t AngleSensorBackendProbeAddr(uint8_t addr7)
{
    uint8_t ack = 0U;

    if (s_initDone == 0U)
    {
        return 0U;
    }

    Mt6701I2cClearErrors();
    I2C_EnableGenerateStart(I2C2);
    if (Mt6701I2cWaitEvent(I2C_EVENT_MASTER_MODE_SELECT) != 0U)
    {
        I2C_Tx7BitAddress(I2C2, (uint8_t)(addr7 << 1), I2C_DIRECTION_TX);
        ack = Mt6701I2cWaitEvent(I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED);
    }
    I2C_EnableGenerateStop(I2C2);
    if (ack == 0U)
    {
        Mt6701I2cClearErrors();
    }
    return ack;
}

#endif /* ANGLE_SENSOR == ANGLE_SENSOR_MT6701 */
