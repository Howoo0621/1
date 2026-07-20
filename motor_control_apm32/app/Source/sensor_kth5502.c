/*
 * sensor_kth5502.c — Conntek KTH5502 backend for the angle-sensor adapter.
 *
 * KTH5502 vertical-hall absolute angle sensor over hardware I2C2. Unlike the
 * MT6701 (plain register reads) it uses a command protocol:
 *   - CMD_CM (0x16): enter continuous-measurement mode (done once at init).
 *   - CMD_RM_ANGLE (0x44): read-measurement, angle only. Returns the frame
 *     [Status, Angle[15:8], Angle[7:0], CRC8]; the angle is 16-bit unsigned
 *     over the full 0..360deg turn. (RM command = 0x4X, X = {magn,angle,0,0};
 *     angle-only => X = 0b0100.)
 * Fixed 7-bit I2C address 0x6A (standard-line model). Selected when
 * ANGLE_SENSOR == ANGLE_SENSOR_KTH5502 (board_config.h). Implements only the
 * backend contract in angle_sensor_backend.h.
 */
#include "board_config.h"

#if ANGLE_SENSOR == ANGLE_SENSOR_KTH5502

#include "angle_sensor_backend.h"
#include "apm32f10x_gpio.h"
#include "apm32f10x_i2c.h"
#include "apm32f10x_rcm.h"
#include <stddef.h>

#define KTH5502_I2C_ADDR_WRITE  ((uint8_t)(KTH5502_I2C_ADDR << 1U))
#define KTH5502_I2C_ADDR_READ   ((uint8_t)((KTH5502_I2C_ADDR << 1U) | 0x01U))
#define KTH5502_I2C_TIMEOUT     10000U
#define KTH5502_COUNTS_PER_REV  65536.0f   /* 16-bit */

#define KTH5502_CMD_CM          0x16U      /* enter continuous measurement mode */
#define KTH5502_CMD_EX          0x80U      /* exit measurement -> idle           */
#define KTH5502_CMD_RM_ANGLE    0x44U      /* read measurement: AngleXYplane only */

static uint8_t s_initDone = 0U;

static uint8_t Kth5502I2cWaitEvent(I2C_EVENT_T event)
{
    uint32_t timeout = KTH5502_I2C_TIMEOUT;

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

static uint8_t Kth5502I2cWaitFlag(I2C_FLAG_T flag)
{
    uint32_t timeout = KTH5502_I2C_TIMEOUT;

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

static void Kth5502I2cClearErrors(void)
{
    I2C_ClearStatusFlag(I2C2, I2C_FLAG_AE);
    I2C_ClearStatusFlag(I2C2, I2C_FLAG_BERR);
    I2C_ClearStatusFlag(I2C2, I2C_FLAG_AL);
}

static void Kth5502I2cRecover(void)
{
    I2C_EnableGenerateStop(I2C2);
    Kth5502I2cClearErrors();
}

/* Write a single command byte (START, addr+W, cmd, STOP). */
static uint8_t Kth5502SendCommand(uint8_t cmd)
{
    uint8_t ok = 0U;

    if (s_initDone == 0U)
    {
        return 0U;
    }

    Kth5502I2cClearErrors();

    I2C_EnableGenerateStart(I2C2);
    if (Kth5502I2cWaitEvent(I2C_EVENT_MASTER_MODE_SELECT) == 0U)
    {
        goto done;
    }

    I2C_Tx7BitAddress(I2C2, KTH5502_I2C_ADDR_WRITE, I2C_DIRECTION_TX);
    if (Kth5502I2cWaitEvent(I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED) == 0U)
    {
        goto done;
    }

    I2C_TxData(I2C2, cmd);
    if (Kth5502I2cWaitEvent(I2C_EVENT_MASTER_BYTE_TRANSMITTED) == 0U)
    {
        goto done;
    }

    ok = 1U;

done:
    I2C_EnableGenerateStop(I2C2);
    if (ok == 0U)
    {
        Kth5502I2cClearErrors();
    }
    return ok;
}

/* Issue a read-measurement command and read back its frame in one transaction:
 * START, addr+W, cmd, repeated-START, addr+R, read n bytes, NACK+STOP on the
 * last. buf[0] is the Status byte. n must be >= 3; the last three bytes use the
 * APM32/STM32 receiver BTC tail so the NACK lands on exactly the last byte. */
static uint8_t Kth5502ReadFrame(uint8_t cmd, uint8_t *buf, uint8_t n)
{
    uint8_t ok = 0U;
    uint8_t i;

    if ((s_initDone == 0U) || (buf == NULL) || (n < 3U))
    {
        return 0U;
    }

    Kth5502I2cClearErrors();

    I2C_EnableGenerateStart(I2C2);
    if (Kth5502I2cWaitEvent(I2C_EVENT_MASTER_MODE_SELECT) == 0U)
    {
        goto done;
    }

    I2C_Tx7BitAddress(I2C2, KTH5502_I2C_ADDR_WRITE, I2C_DIRECTION_TX);
    if (Kth5502I2cWaitEvent(I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED) == 0U)
    {
        goto done;
    }

    I2C_TxData(I2C2, cmd);
    if (Kth5502I2cWaitEvent(I2C_EVENT_MASTER_BYTE_TRANSMITTED) == 0U)
    {
        goto done;
    }

    /* Repeated start into receiver mode, ACK enabled for the leading bytes. */
    I2C_EnableAcknowledge(I2C2);
    I2C_EnableGenerateStart(I2C2);
    if (Kth5502I2cWaitEvent(I2C_EVENT_MASTER_MODE_SELECT) == 0U)
    {
        goto done;
    }

    I2C_Tx7BitAddress(I2C2, KTH5502_I2C_ADDR_READ, I2C_DIRECTION_RX);
    if (Kth5502I2cWaitEvent(I2C_EVENT_MASTER_RECEIVER_MODE_SELECTED) == 0U)
    {
        goto done;
    }

    /* All but the final three bytes are plain ACKed reads. */
    for (i = 0U; (uint8_t)(i + 3U) < n; i++)
    {
        if (Kth5502I2cWaitFlag(I2C_FLAG_RXBNE) == 0U)
        {
            goto done;
        }
        buf[i] = I2C_RxData(I2C2);
    }

    /* Final three bytes: wait for BTC (DataN-2 in DR, DataN-1 in the shift
     * register), clear ACK, read DataN-2, STOP, read DataN-1, then DataN. */
    if (Kth5502I2cWaitFlag(I2C_FLAG_BTC) == 0U)
    {
        goto done;
    }
    I2C_DisableAcknowledge(I2C2);
    buf[i++] = I2C_RxData(I2C2);
    I2C_EnableGenerateStop(I2C2);
    buf[i++] = I2C_RxData(I2C2);
    if (Kth5502I2cWaitFlag(I2C_FLAG_RXBNE) == 0U)
    {
        goto done;
    }
    buf[i] = I2C_RxData(I2C2);
    ok = 1U;

done:
    if (ok == 0U)
    {
        Kth5502I2cRecover();
    }
    return ok;
}

/* Recover a wedged I2C bus before handing the pins to the hardware peripheral.
 * Motor-PWM noise can corrupt a transaction mid-byte and leave the sensor
 * holding SDA low, which the peripheral cannot clear on its own. Drive SCL as a
 * GPIO and clock up to 9 pulses until SDA is released, then issue a manual STOP.
 * This is the standard stuck-bus unwedge and makes init reliable across warm
 * resets that catch the bus mid-transaction. */
static void Kth5502BusRecover(void)
{
    GPIO_Config_T gpio;
    volatile uint32_t d;
    int i;

    /* SCL push-pull output, SDA open-drain (released high so we can read it). */
    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = BOARD_I2C_SCL_PIN;
    gpio.mode  = GPIO_MODE_OUT_PP;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOB, &gpio);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin   = BOARD_I2C_SDA_PIN;
    gpio.mode  = GPIO_MODE_OUT_OD;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOB, &gpio);
    GPIO_SetBit(GPIOB, BOARD_I2C_SDA_PIN);   /* release SDA */

    for (i = 0; i < 9; i++)
    {
        if (GPIO_ReadInputBit(GPIOB, BOARD_I2C_SDA_PIN) != 0U)
        {
            break;                            /* SDA released -> bus free */
        }
        GPIO_ResetBit(GPIOB, BOARD_I2C_SCL_PIN);
        for (d = 0U; d < 400U; d++) { }       /* ~half a 100 kHz bit */
        GPIO_SetBit(GPIOB, BOARD_I2C_SCL_PIN);
        for (d = 0U; d < 400U; d++) { }
    }

    /* Manual STOP: SDA low->high while SCL high. */
    GPIO_ResetBit(GPIOB, BOARD_I2C_SDA_PIN);
    for (d = 0U; d < 400U; d++) { }
    GPIO_SetBit(GPIOB, BOARD_I2C_SCL_PIN);
    for (d = 0U; d < 400U; d++) { }
    GPIO_SetBit(GPIOB, BOARD_I2C_SDA_PIN);
    for (d = 0U; d < 400U; d++) { }
}

/* (Re)configure the I2C bus + peripheral: unwedge the bus, then reset and
 * re-init I2C2. Safe to call at any time (init or runtime recovery). */
static void Kth5502ConfigureBus(void)
{
    GPIO_Config_T gpio;
    I2C_Config_T i2c;

    RCM_EnableAPB2PeriphClock(RCM_APB2_PERIPH_GPIOB | RCM_APB2_PERIPH_AFIO);
    RCM_EnableAPB1PeriphClock(RCM_APB1_PERIPH_I2C2);

    Kth5502BusRecover();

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

/* Put the sensor into continuous-measurement mode from any prior state. EX
 * first (idle): in CM mode the chip rejects every command except a data read,
 * so re-sending CM without exiting would wedge the bus (datasheet 9.3). */
static void Kth5502EnterContinuous(void)
{
    volatile uint32_t d;

    (void)Kth5502SendCommand(KTH5502_CMD_EX);
    for (d = 0U; d < 150000U; d++) { }        /* ~2 ms: one measurement period */
    (void)Kth5502SendCommand(KTH5502_CMD_CM);
}

/* Runtime self-heal: motor-PWM noise can wedge the I2C bus mid-transaction, and
 * once wedged the peripheral cannot clear it on its own. Re-init the bus and
 * re-enter CM so reads recover without a reboot. */
static void Kth5502Recover(void)
{
    Kth5502ConfigureBus();
    Kth5502EnterContinuous();
}

void AngleSensorBackendInit(void)
{
    volatile uint32_t settle;

    Kth5502ConfigureBus();

    /* The KTH5502 loads its OTP within 4 ms of power-on; no I2C traffic is
     * allowed during that window. Busy-wait ~6 ms (72 MHz core) first. */
    for (settle = 0U; settle < 430000U; settle++)
    {
    }

    Kth5502EnterContinuous();
}

uint8_t AngleSensorBackendReadRawCount(uint16_t *rawCount)
{
    /* Read the full read-measurement frame [Status, Angle[15:8], Angle[7:0],
     * CRC]: reading the complete frame the chip emits (NACK on the CRC byte,
     * not mid-frame) keeps its I2C state machine clean. A measurement in flight
     * can occasionally NACK the request, so retry a few times — each attempt is
     * a short 100 kHz transaction, well within the 10 ms control tick. */
    uint8_t frame[4];
    uint8_t attempt;

    if (rawCount == NULL)
    {
        return 0U;
    }

    for (attempt = 0U; attempt < 3U; attempt++)
    {
        if (Kth5502ReadFrame(KTH5502_CMD_RM_ANGLE, frame, sizeof(frame)) != 0U)
        {
            *rawCount = (uint16_t)(((uint16_t)frame[1] << 8) | frame[2]);
            return 1U;
        }
    }

    /* Quick retries failed: the bus is likely wedged by motor-PWM noise. Re-init
     * it and try once more so a transient wedge doesn't fault the control loop. */
    Kth5502Recover();
    if (Kth5502ReadFrame(KTH5502_CMD_RM_ANGLE, frame, sizeof(frame)) != 0U)
    {
        *rawCount = (uint16_t)(((uint16_t)frame[1] << 8) | frame[2]);
        return 1U;
    }
    return 0U;
}

float AngleSensorBackendCountsPerRev(void)
{
    return KTH5502_COUNTS_PER_REV;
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

    Kth5502I2cClearErrors();
    I2C_EnableGenerateStart(I2C2);
    if (Kth5502I2cWaitEvent(I2C_EVENT_MASTER_MODE_SELECT) != 0U)
    {
        I2C_Tx7BitAddress(I2C2, (uint8_t)(addr7 << 1), I2C_DIRECTION_TX);
        ack = Kth5502I2cWaitEvent(I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED);
    }
    I2C_EnableGenerateStop(I2C2);
    if (ack == 0U)
    {
        Kth5502I2cClearErrors();
    }
    return ack;
}

#endif /* ANGLE_SENSOR == ANGLE_SENSOR_KTH5502 */
