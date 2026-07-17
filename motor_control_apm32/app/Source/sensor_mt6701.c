#include "sensor_mt6701.h"
#include "sensor_error.h"
#include "board_config.h"
#include "app_config.h"
#include "apm32f10x_gpio.h"
#include "apm32f10x_i2c.h"
#include "apm32f10x_rcm.h"
#include <math.h>
#include <stddef.h>

static uint8_t s_initDone = 0U;
static uint8_t s_errorCount = 0U;
static uint16_t s_lastRawCount = 0U;
static uint16_t s_lastMagnitude = 0U;
static uint8_t s_lastStatus = 0U;
static uint8_t s_lastCrcOk = 1U;
static uint8_t s_lastReadOk = 0U;
static uint8_t s_angleMapValid = 0U;
static uint8_t s_angleMode = SENSOR_ANGLE_MODE_NONE;
static uint16_t s_zeroRawCount = 0U;
static int8_t s_rawDirection = 0;
static float s_rawAtMinDeg = 0.0f;
static float s_rawAtMaxDeg = 0.0f;
static float s_mappedMinDeg = 0.0f;
static float s_mappedMaxDeg = 0.0f;
static float s_rawSpanDeg = 1.0f;

#ifdef SENSOR_KTH5502
#define SENSOR_I2C_ADDR          BOARD_KTH5502_I2C_ADDR
#define SENSOR_RAW_FULL_SCALE    BOARD_KTH5502_FULL_SCALE
#define KTH5502_CMD_READ_MEAS    0x4CU
#define KTH5502_CMD_CONTINUOUS   0x16U
#define KTH5502_CMD_READ_REG     0x50U
#define KTH5502_STATUS_FAILING   0x10U
static uint8_t s_kthContinuous = 0U;
#else
#define SENSOR_I2C_ADDR          BOARD_MT6701_I2C_ADDR
#define SENSOR_RAW_FULL_SCALE    16384U
#endif

static float Mt6701WrapDeg(float angleDeg)
{
    while (angleDeg >= 360.0f)
    {
        angleDeg -= 360.0f;
    }
    while (angleDeg < 0.0f)
    {
        angleDeg += 360.0f;
    }
    return angleDeg;
}
static float Mt6701SignedAngleDelta(float fromDeg, float toDeg)
{
    float delta = Mt6701WrapDeg(toDeg) - Mt6701WrapDeg(fromDeg);
    while (delta > 180.0f)
    {
        delta -= 360.0f;
    }
    while (delta < -180.0f)
    {
        delta += 360.0f;
    }
    return delta;
}
static float Mt6701MapRawDeg(float rawDeg)
{
    float delta;
    float ratio;
    if (s_angleMapValid == 0U)
    {
        return rawDeg;
    }
    if (s_rawSpanDeg >= 0.0f)
    {
        delta = Mt6701WrapDeg(rawDeg) - Mt6701WrapDeg(s_rawAtMinDeg);
        if (delta < 0.0f)
        {
            delta += 360.0f;
        }
    }
    else
    {
        delta = Mt6701WrapDeg(s_rawAtMinDeg) - Mt6701WrapDeg(rawDeg);
        if (delta < 0.0f)
        {
            delta += 360.0f;
        }
    }
    if (delta > fabsf(s_rawSpanDeg))
    {
        float overshootFromMax = delta - fabsf(s_rawSpanDeg);
        float overshootFromMin = 360.0f - delta;
        delta = (overshootFromMax <= overshootFromMin) ? fabsf(s_rawSpanDeg) : 0.0f;
    }
    ratio = delta / fabsf(s_rawSpanDeg);
    if (ratio < 0.0f)
    {
        ratio = 0.0f;
    }
    if (ratio > 1.0f)
    {
        ratio = 1.0f;
    }
    return s_mappedMinDeg + ratio * (s_mappedMaxDeg - s_mappedMinDeg);
}
#define MT6701_I2C_ADDR_WRITE  ((uint8_t)(SENSOR_I2C_ADDR << 1U))
#define MT6701_I2C_ADDR_READ   ((uint8_t)((SENSOR_I2C_ADDR << 1U) | 0x01U))
#define MT6701_I2C_TIMEOUT     10000U

#ifdef SENSOR_KTH5502
static void Mt6701Delay(void)
{
    volatile uint32_t delay = 80U;
    while (delay--)
    {
    }
}

static void Mt6701SclHigh(void)
{
    GPIO_SetBit(GPIOB, BOARD_I2C_SCL_PIN);
    Mt6701Delay();
}

static void Mt6701SclLow(void)
{
    GPIO_ResetBit(GPIOB, BOARD_I2C_SCL_PIN);
    Mt6701Delay();
}

static void Mt6701SdaHigh(void)
{
    GPIO_SetBit(GPIOB, BOARD_I2C_SDA_PIN);
    Mt6701Delay();
}

static void Mt6701SdaLow(void)
{
    GPIO_ResetBit(GPIOB, BOARD_I2C_SDA_PIN);
    Mt6701Delay();
}

static uint8_t Mt6701SdaRead(void)
{
    return (GPIO_ReadInputBit(GPIOB, BOARD_I2C_SDA_PIN) != 0U) ? 1U : 0U;
}

static uint8_t Mt6701WaitSclReleased(void)
{
    GPIO_SetBit(GPIOB, BOARD_I2C_SCL_PIN);
    Mt6701Delay();

    return 1U;
}

static void Mt6701Start(void)
{
    Mt6701SdaHigh();
    Mt6701WaitSclReleased();
    Mt6701SdaLow();
    Mt6701SclLow();
}

static void Mt6701Stop(void)
{
    Mt6701SdaLow();
    Mt6701WaitSclReleased();
    Mt6701SdaHigh();
}

static uint8_t Mt6701WriteByte(uint8_t byte)
{
    uint8_t mask;
    uint8_t ack;

    for (mask = 0x80U; mask != 0U; mask >>= 1U)
    {
        if ((byte & mask) != 0U)
        {
            Mt6701SdaHigh();
        }
        else
        {
            Mt6701SdaLow();
        }

        if (Mt6701WaitSclReleased() == 0U)
        {
            return 0U;
        }
        Mt6701SclLow();
    }

    Mt6701SdaHigh();
    if (Mt6701WaitSclReleased() == 0U)
    {
        return 0U;
    }
    ack = (Mt6701SdaRead() == 0U) ? 1U : 0U;
    Mt6701SclLow();

    return ack;
}

static uint8_t Mt6701ReadByte(uint8_t ack)
{
    uint8_t mask;
    uint8_t byte = 0U;

    Mt6701SdaHigh();

    for (mask = 0x80U; mask != 0U; mask >>= 1U)
    {
        if (Mt6701WaitSclReleased() == 0U)
        {
            return 0U;
        }
        if (Mt6701SdaRead() != 0U)
        {
            byte |= mask;
        }
        Mt6701SclLow();
    }

    if (ack != 0U)
    {
        Mt6701SdaLow();
    }
    else
    {
        Mt6701SdaHigh();
    }

    (void)Mt6701WaitSclReleased();
    Mt6701SclLow();
    Mt6701SdaHigh();

    return byte;
}
#endif

#ifdef SENSOR_KTH5502
static uint8_t Kth5502Crc8Core(const uint8_t *data, uint8_t len)
{
    uint8_t crc = 0U;
    uint8_t i;
    uint8_t bit;

    for (i = 0U; i < len; i++)
    {
        crc ^= data[i];
        for (bit = 0U; bit < 8U; bit++)
        {
            if ((crc & 0x80U) != 0U)
            {
                crc = (uint8_t)((crc << 1) ^ 0x07U);
            }
            else
            {
                crc <<= 1;
            }
        }
    }

    return crc;
}

static uint8_t Kth5502CrcMatches(const uint8_t *data, uint8_t len, uint8_t expected)
{
    uint8_t crc = Kth5502Crc8Core(data, len);

    /* Accept both CRC8/ITU xorout conventions used by KTH5502 suppliers. */
    return ((crc == expected) || ((uint8_t)(crc ^ 0x55U) == expected)) ? 1U : 0U;
}

static uint8_t Kth5502WriteCommandRead(uint8_t cmd, uint8_t *rx, uint8_t rxLen)
{
    uint8_t ok = 0U;
    uint8_t i;

    if ((s_initDone == 0U) || (rx == NULL) || (rxLen == 0U))
    {
        return 0U;
    }

    Mt6701Start();
    if (Mt6701WriteByte(MT6701_I2C_ADDR_WRITE) == 0U)
    {
        goto done;
    }
    if (Mt6701WriteByte(cmd) == 0U)
    {
        goto done;
    }

    Mt6701Start();
    if (Mt6701WriteByte(MT6701_I2C_ADDR_READ) == 0U)
    {
        goto done;
    }

    for (i = 0U; i < rxLen; i++)
    {
        rx[i] = Mt6701ReadByte((i + 1U < rxLen) ? 1U : 0U);
    }
    ok = 1U;

done:
    Mt6701Stop();
    return ok;
}

static uint8_t Kth5502ReadReg16(uint8_t reg, uint16_t *value)
{
    uint8_t rx[3] = {0U, 0U, 0U};
    uint8_t ok = 0U;

    if ((s_initDone == 0U) || (value == NULL))
    {
        return 0U;
    }

    Mt6701Start();
    if (Mt6701WriteByte(MT6701_I2C_ADDR_WRITE) == 0U)
    {
        goto done;
    }
    if (Mt6701WriteByte(KTH5502_CMD_READ_REG) == 0U)
    {
        goto done;
    }
    if (Mt6701WriteByte((uint8_t)(reg << 2U)) == 0U)
    {
        goto done;
    }

    Mt6701Start();
    if (Mt6701WriteByte(MT6701_I2C_ADDR_READ) == 0U)
    {
        goto done;
    }
    rx[0] = Mt6701ReadByte(1U);
    rx[1] = Mt6701ReadByte(1U);
    rx[2] = Mt6701ReadByte(0U);

    s_lastStatus = rx[0];
    if ((rx[0] & KTH5502_STATUS_FAILING) == 0U)
    {
        *value = (uint16_t)(((uint16_t)rx[1] << 8) | rx[2]);
        ok = 1U;
    }

done:
    Mt6701Stop();
    return ok;
}

static uint8_t Kth5502EnterContinuous(void)
{
    uint8_t status = 0U;

    if (s_kthContinuous != 0U)
    {
        return 1U;
    }
    if (Kth5502WriteCommandRead(KTH5502_CMD_CONTINUOUS, &status, 1U) == 0U)
    {
        return 0U;
    }
    s_lastStatus = status;
    if ((status & KTH5502_STATUS_FAILING) != 0U)
    {
        return 0U;
    }
    s_kthContinuous = 1U;
    return 1U;
}
#endif

#ifndef SENSOR_KTH5502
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
 * addr+R, read 1 byte, NACK, stop). The angle's two bytes are read with two
 * separate calls (see Mt6701ReadAngleRaw) rather than a single multi-byte burst
 * ON PURPOSE: a burst read would rely on the device auto-incrementing its
 * register pointer, and if it does not, the second byte just repeats the first,
 * turning the 14-bit angle into a ~1.4 deg staircase (frozen within each
 * high-byte band) — which makes calibration's stable-angle detector fire after
 * a tiny move. Addressing each register explicitly avoids that dependency. */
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
#endif

void Mt6701Init(void)
{
    GPIO_Config_T gpio;
#ifndef SENSOR_KTH5502
    I2C_Config_T i2c;
#endif

    RCM_EnableAPB2PeriphClock(RCM_APB2_PERIPH_GPIOB | RCM_APB2_PERIPH_AFIO);
#ifndef SENSOR_KTH5502
    RCM_EnableAPB1PeriphClock(RCM_APB1_PERIPH_I2C2);
#endif

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = BOARD_I2C_SCL_PIN | BOARD_I2C_SDA_PIN;
#ifdef SENSOR_KTH5502
    gpio.mode  = GPIO_MODE_OUT_OD;
#else
    gpio.mode  = GPIO_MODE_AF_OD;
#endif
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOB, &gpio);

#ifdef SENSOR_KTH5502
    Mt6701SdaHigh();
    Mt6701SclHigh();
#else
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
#endif

    s_initDone = 1U;
    s_lastMagnitude = 0U;
    s_lastStatus = 0U;
    s_lastCrcOk = 1U;
    s_lastReadOk = 0U;
#ifdef SENSOR_KTH5502
    s_kthContinuous = 0U;
    {
        uint16_t i;
        for (i = 0U; i < 500U; i++)
        {
            Mt6701Delay();
        }
    }
    (void)Kth5502EnterContinuous();
#endif
}

uint8_t Mt6701ReadAngleRaw(uint16_t *rawAngle)
{
#ifdef SENSOR_KTH5502
    uint8_t rx[6] = {0U, 0U, 0U, 0U, 0U, 0U};
    uint8_t ok;

    if ((rawAngle == NULL) ||
        (Kth5502EnterContinuous() == 0U) ||
        (Kth5502WriteCommandRead(KTH5502_CMD_READ_MEAS, rx,
                                 (uint8_t)sizeof(rx)) == 0U))
    {
        s_lastReadOk = 0U;
        s_errorCount = SensorErrorCountUpdate(s_errorCount, 0U);
        return 0U;
    }

    s_lastStatus = rx[0];
    *rawAngle = (uint16_t)(((uint16_t)rx[1] << 8) | rx[2]);
    s_lastMagnitude = (uint16_t)(((uint16_t)rx[3] << 8) | rx[4]);
    s_lastCrcOk = (Kth5502CrcMatches(rx, 5U, rx[5]) != 0U ||
                   Kth5502CrcMatches(&rx[1], 4U, rx[5]) != 0U) ? 1U : 0U;
    s_lastRawCount = *rawAngle;

    ok = ((rx[0] & KTH5502_STATUS_FAILING) == 0U) ? 1U : 0U;
    s_lastReadOk = ok;
    s_errorCount = SensorErrorCountUpdate(s_errorCount, ok);
    return ok;
#else
    uint8_t hi = 0U;
    uint8_t lo = 0U;

    /* Two separate single-register reads (NOT one burst) — see Mt6701ReadReg
     * for why. 14-bit angle = ANGLE_H[7:0] (high 8) | ANGLE_L[7:2] (low 6). */
    if ((rawAngle == NULL) ||
        (Mt6701ReadReg(BOARD_MT6701_ANGLE_H, &hi) == 0U) ||
        (Mt6701ReadReg(BOARD_MT6701_ANGLE_L, &lo) == 0U))
    {
        s_lastReadOk = 0U;
        s_errorCount = SensorErrorCountUpdate(s_errorCount, 0U);
        return 0U;
    }

    *rawAngle = (uint16_t)(((uint16_t)hi << 6) | (lo >> 2));
    s_lastRawCount = *rawAngle;
    s_lastReadOk = 1U;
    s_errorCount = SensorErrorCountUpdate(s_errorCount, 1U);
    return 1U;
#endif
}

uint8_t Mt6701ReadAngleDeg(float *angleDeg)
{
    uint16_t rawAngle = 0U;
    float rawDeg;
    float mappedDeg;
    if ((angleDeg == NULL) || (Mt6701ReadAngleRaw(&rawAngle) == 0U))
    {
        return 0U;
    }
    if (s_angleMode == SENSOR_ANGLE_MODE_ZERO_NATIVE)
    {
        mappedDeg = ((float)Mt6701GetZeroDeltaCount() * 360.0f) /
                    (float)SENSOR_RAW_FULL_SCALE;
    }
    else
    {
        rawDeg = ((float)rawAngle * 360.0f) / (float)SENSOR_RAW_FULL_SCALE;
        mappedDeg = Mt6701MapRawDeg(rawDeg);
    }
    if (mappedDeg < 0.0f)
    {
        mappedDeg = 0.0f;
    }
    if (mappedDeg > 360.0f)
    {
        mappedDeg = 360.0f;
    }
    *angleDeg = mappedDeg;
    return 1U;
}
uint8_t Mt6701SetAngleMap(float rawAtMinDeg, float rawAtMaxDeg,
                          float mappedMinDeg, float mappedMaxDeg)
{
    float span = Mt6701SignedAngleDelta(rawAtMinDeg, rawAtMaxDeg);
    if (fabsf(span) < 1.0f)
    {
        s_angleMapValid = 0U;
        s_angleMode = SENSOR_ANGLE_MODE_NONE;
        return 0U;
    }
    s_rawAtMinDeg = rawAtMinDeg;
    s_rawAtMaxDeg = rawAtMaxDeg;
    s_mappedMinDeg = mappedMinDeg;
    s_mappedMaxDeg = mappedMaxDeg;
    s_rawSpanDeg = span;
    s_angleMapValid = 1U;
    s_angleMode = SENSOR_ANGLE_MODE_TWO_POINT;
    s_zeroRawCount = 0U;
    s_rawDirection = 0;
    return 1U;
}

uint8_t Mt6701SetZeroOffset(uint16_t zeroRaw, int8_t rawDirection)
{
#ifdef SENSOR_KTH5502
    if ((rawDirection != -1) && (rawDirection != 1))
    {
        return 0U;
    }

    s_zeroRawCount = zeroRaw;
    s_rawDirection = rawDirection;
    s_rawAtMinDeg = ((float)zeroRaw * 360.0f) / (float)SENSOR_RAW_FULL_SCALE;
    s_rawAtMaxDeg = 0.0f;
    s_mappedMinDeg = 0.0f;
    s_mappedMaxDeg = 0.0f;
    s_rawSpanDeg = 0.0f;
    s_angleMapValid = 1U;
    s_angleMode = SENSOR_ANGLE_MODE_ZERO_NATIVE;
    return 1U;
#else
    (void)zeroRaw;
    (void)rawDirection;
    return 0U;
#endif
}

void Mt6701ClearAngleMap(void)
{
    s_angleMapValid = 0U;
    s_angleMode = SENSOR_ANGLE_MODE_NONE;
    s_zeroRawCount = 0U;
    s_rawDirection = 0;
    s_rawAtMinDeg = 0.0f;
    s_rawAtMaxDeg = 0.0f;
    s_mappedMinDeg = 0.0f;
    s_mappedMaxDeg = 0.0f;
    s_rawSpanDeg = 1.0f;
}
uint8_t Mt6701AngleMapIsValid(void)
{
    return s_angleMapValid;
}

uint8_t Mt6701GetAngleMode(void)
{
    return s_angleMode;
}

uint16_t Mt6701GetZeroRawCount(void)
{
    return s_zeroRawCount;
}

int8_t Mt6701GetRawDirection(void)
{
    return s_rawDirection;
}

int32_t Mt6701GetZeroDeltaCount(void)
{
    int16_t signedDelta;

    if (s_angleMode != SENSOR_ANGLE_MODE_ZERO_NATIVE)
    {
        return 0;
    }

    signedDelta = (int16_t)(s_lastRawCount - s_zeroRawCount);
    return (int32_t)s_rawDirection * (int32_t)signedDelta;
}
float Mt6701GetRawAtMinDeg(void)
{
    return s_rawAtMinDeg;
}
float Mt6701GetRawAtMaxDeg(void)
{
    return s_rawAtMaxDeg;
}
float Mt6701GetRawSpanDeg(void)
{
    return s_rawSpanDeg;
}
float Mt6701GetLastRawDeg(void)
{
    return ((float)s_lastRawCount * 360.0f) / (float)SENSOR_RAW_FULL_SCALE;
}
uint8_t Mt6701GetErrorCount(void)
{
    return s_errorCount;
}
uint16_t Mt6701GetLastRawCount(void)
{
    return s_lastRawCount;
}

uint16_t Mt6701GetLastMagnitude(void)
{
    return s_lastMagnitude;
}

uint8_t Mt6701GetLastStatus(void)
{
    return s_lastStatus;
}

uint8_t Mt6701GetLastCrcOk(void)
{
    return s_lastCrcOk;
}

uint8_t Mt6701GetLastReadOk(void)
{
    return s_lastReadOk;
}

/* ---------------------------------------------------------------- */
/* Bring-up diagnostics (MT6701_DIAG build)                          */
/* ---------------------------------------------------------------- */
uint8_t Mt6701DebugIdleLines(void)
{
    uint8_t v = 0U;

#ifdef SENSOR_KTH5502
    Mt6701SdaHigh();
    Mt6701SclHigh();
    Mt6701Delay();
#endif
    if (GPIO_ReadInputBit(GPIOB, BOARD_I2C_SDA_PIN) != 0U) { v |= 0x01U; }
    if (GPIO_ReadInputBit(GPIOB, BOARD_I2C_SCL_PIN) != 0U) { v |= 0x02U; }
    return v;
}

uint8_t Mt6701DebugProbeAddr(uint8_t addr7)
{
#ifdef SENSOR_KTH5502
    uint8_t ack;

    Mt6701Start();
    ack = Mt6701WriteByte((uint8_t)((addr7 << 1) | 0U));
    Mt6701Stop();
    return ack;
#else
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
#endif
}

uint8_t Mt6701DebugReadReg(uint8_t reg, uint8_t *value)
{
#ifdef SENSOR_KTH5502
    uint16_t word = 0U;

    if ((value == NULL) || (Kth5502ReadReg16(reg, &word) == 0U))
    {
        return 0U;
    }
    *value = (uint8_t)(word & 0xFFU);
    return 1U;
#else
    return Mt6701ReadReg(reg, value);
#endif
}
