#include "main.h"
#include "app_config.h"
#include "board_config.h"
#include "board_driver.h"
#include "can_service.h"
#include "sensor_mt6701.h"
#include "sensor_error.h"
#include "system_state.h"
#include "system_tick.h"
#include "motor_controller.h"
#include "calib_storage.h"
#include "node_id.h"
#include "bootloader_update.h"
#include "adc_service.h"
#include "control_protection.h"
#include "apm32f10x_gpio.h"
#include "apm32f10x_rcm.h"
#include "apm32f10x_usart.h"
#include "apm32f10x_pmu.h"
#include "apm32f10x_bakpr.h"
#include "ota_layout.h"
#include "string.h"

#ifdef TEST_BUILD
#include "test_shell.h"
#endif

static motor_ctrl_t s_motor;
static uint8_t s_sensorErrorReported = 0U;
#ifndef TEST_BUILD
static uint8_t s_debugCmdBuffer[64];
static uint8_t s_debugCmdIndex = 0U;
#endif

#ifdef SENSOR_KTH5502
#define SENSOR_RAW_FULL_SCALE BOARD_KTH5502_FULL_SCALE
#elif defined(MT6701)
#define SENSOR_RAW_FULL_SCALE 16384U
#endif

static void DebugUartSendChar(char ch)
{
    while (USART_ReadStatusFlag(USART1, USART_FLAG_TXBE) == RESET)
    {
    }
    USART_TxData(USART1, (uint16_t)ch);
}

static void DebugUartSendString(const char *str)
{
    if (str == 0)
    {
        return;
    }

    while (*str != '\0')
    {
        DebugUartSendChar(*str);
        str++;
    }
}

static void DebugUartSendUint(uint32_t value)
{
    char buffer[10];
    uint8_t index = 0U;

    if (value == 0U)
    {
        DebugUartSendChar('0');
        return;
    }

    while ((value > 0U) && (index < sizeof(buffer)))
    {
        buffer[index] = (char)('0' + (value % 10U));
        value /= 10U;
        index++;
    }

    while (index > 0U)
    {
        index--;
        DebugUartSendChar(buffer[index]);
    }
}

static void DebugUartSendLineEnd(void)
{
    DebugUartSendString("\r\n");
}

static void DebugUartSendInt(int32_t value)
{
    if (value < 0)
    {
        DebugUartSendChar('-');
        DebugUartSendUint((uint32_t)(-value));
    }
    else
    {
        DebugUartSendUint((uint32_t)value);
    }
}

static void DebugUartSendFloatX100(float value)
{
    int32_t scaled;

    if (value < 0.0f)
    {
        value = -value;
        DebugUartSendChar('-');
    }

    scaled = (int32_t)((value * 100.0f) + 0.5f);
    DebugUartSendUint((uint32_t)(scaled / 100));
    DebugUartSendChar('.');
    if ((scaled % 100) < 10)
    {
        DebugUartSendChar('0');
    }
    DebugUartSendUint((uint32_t)(scaled % 100));
}

static void DebugUartSendHexNibble(uint8_t value)
{
    value &= 0x0FU;
    DebugUartSendChar((value < 10U) ? (char)('0' + value) : (char)('A' + value - 10U));
}

static void DebugUartSendHex8(uint8_t value)
{
    DebugUartSendString("0x");
    DebugUartSendHexNibble((uint8_t)(value >> 4));
    DebugUartSendHexNibble(value);
}

static void DebugUartSendCommandSummary(const CanCommandFrame_t *cmd)
{
    DebugUartSendString("CAN cmd base=");
    DebugUartSendUint(cmd->base_mode);
    DebugUartSendString(" sub=");
    DebugUartSendUint(cmd->sub_mode);
    DebugUartSendString(" target=");
    DebugUartSendUint(cmd->target_id);
    DebugUartSendString(" angle=");
    DebugUartSendFloatX100(cmd->target_angle);
    DebugUartSendString(" value=");
    DebugUartSendInt(cmd->value);
    DebugUartSendString(" cfg_pwm=");
    DebugUartSendUint(cmd->config_pwm);
    DebugUartSendString(" cfg_ext=");
    DebugUartSendHex8(cmd->config_ext_cmd);
    DebugUartSendLineEnd();
}

#ifndef HALLER_TEST
static void DebugUartSendRuntimeStatus(float angle)
{
    DebugUartSendString("RUN state=");
    DebugUartSendUint((uint32_t)SystemStateGet());
    DebugUartSendString(" status=");
    DebugUartSendUint(s_motor.status_code);
    DebugUartSendString(" sub=");
    DebugUartSendUint(s_motor.sub_mode);
    DebugUartSendString(" angle=");
    DebugUartSendFloatX100(angle);
    DebugUartSendString(" target=");
    DebugUartSendFloatX100(s_motor.target_angle);
    DebugUartSendString(" pwm=");
    DebugUartSendInt(s_motor.actual_pwm);
    DebugUartSendString(" raw=");
    DebugUartSendFloatX100(Mt6701GetLastRawDeg());
    DebugUartSendString(" map=");
    DebugUartSendUint(Mt6701AngleMapIsValid());
    DebugUartSendString(" min=");
    DebugUartSendFloatX100(Mt6701GetRawAtMinDeg());
    DebugUartSendString(" max=");
    DebugUartSendFloatX100(Mt6701GetRawAtMaxDeg());
    DebugUartSendString(" span=");
    DebugUartSendFloatX100(Mt6701GetRawSpanDeg());
    DebugUartSendString(" fault=");
    DebugUartSendUint(BoardReadFaultPin());
    DebugUartSendString(" enc_err=");
    DebugUartSendUint(Mt6701GetErrorCount());
    DebugUartSendLineEnd();
}
#endif

static void DebugUartInit(void)
{
    GPIO_Config_T gpio;
    USART_Config_T usartCfg;

    RCM_EnableAPB2PeriphClock(RCM_APB2_PERIPH_GPIOA | RCM_APB2_PERIPH_USART1 | RCM_APB2_PERIPH_AFIO);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin = GPIO_PIN_9;
    gpio.mode = GPIO_MODE_AF_PP;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOA, &gpio);
    GPIO_ConfigPinRemap(GPIO_NO_REMAP_USART1);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin = GPIO_PIN_10;
    gpio.mode = GPIO_MODE_IN_FLOATING;
    GPIO_Config(GPIOA, &gpio);

    USART_ConfigStructInit(&usartCfg);
    usartCfg.baudRate = 115200U;
    usartCfg.wordLength = USART_WORD_LEN_8B;
    usartCfg.stopBits = USART_STOP_BIT_1;
    usartCfg.parity = USART_PARITY_NONE;
    usartCfg.mode = USART_MODE_TX_RX;
    usartCfg.hardwareFlow = USART_HARDWARE_FLOW_NONE;
    USART_Config(USART1, &usartCfg);
    USART_EnableTx(USART1);
    USART_EnableRx(USART1);
    USART_Enable(USART1);

    DebugUartSendString("Debug UART started, USART1 PA9 TX, 115200 8N1");
    DebugUartSendLineEnd();
}

#ifndef TEST_BUILD
static void DebugUartProcessRx(void)
{
    while (USART_ReadStatusFlag(USART1, USART_FLAG_RXBNE) != RESET)
    {
        uint16_t rxData = USART_RxData(USART1);
        uint8_t ch = (uint8_t)(rxData & 0xFFU);

        /* 换行符标志命令完成 */
        if (ch == '\r' || ch == '\n')
        {
            if (s_debugCmdIndex > 0U)
            {
                s_debugCmdBuffer[s_debugCmdIndex] = '\0';

                /* 处理 reset 命令 */
                if ((strcmp((const char*)s_debugCmdBuffer, "reset") == 0) ||
                    (strcmp((const char*)s_debugCmdBuffer, "RESET") == 0))
                {
                    DebugUartSendString("Executing AIRCR software reset (SYSRESETREQ)...");
                    DebugUartSendLineEnd();
                    volatile uint32_t drain;
                    /* 等待 UART FIFO 发送完成 */
                    for (drain = 0U; drain < 400000U; drain++) { }

                    /* 写 AIRCR: VECTKEY=0x05FA (access key), SYSRESETREQ=1 (bit 2) */
                    SCB->AIRCR = 0x05FA0004U;

                    /* 芯片应立即复位，永不到达这里 */
                    for (;;) { }
                }
                else
                {
                    DebugUartSendString("Unknown command: ");
                    DebugUartSendString((const char*)s_debugCmdBuffer);
                    DebugUartSendLineEnd();
                }

                s_debugCmdIndex = 0U;
            }
            DebugUartSendLineEnd();
        }
        /* 可打印字符：缓冲 + 回显 */
        else if (ch >= 32U && ch < 127U && s_debugCmdIndex < sizeof(s_debugCmdBuffer) - 1)
        {
            s_debugCmdBuffer[s_debugCmdIndex++] = ch;
            DebugUartSendChar(ch);  /* 回显 */
        }
    }
}
#endif

typedef enum
{
    CALIB_STATE_IDLE = 0,
#ifdef SENSOR_KTH5502
    CALIB_STATE_LOWER_SEARCH,
    CALIB_STATE_ZERO_SETTLE,
    CALIB_STATE_ZERO_SAMPLE,
#elif defined(MT6701)
    CALIB_STATE_FORWARD_SETTLE,
    CALIB_STATE_FORWARD_SEARCH,
    CALIB_STATE_REVERSE_SETTLE,
    CALIB_STATE_REVERSE_SEARCH,
#endif
    CALIB_STATE_DONE
} CalibrationState_t;

static CalibrationState_t s_calibState = CALIB_STATE_IDLE;
static uint8_t s_calibResult = 0U;
static uint16_t s_calibCycleCount = 0U;
static uint16_t s_calibLastRaw = 0U;
static uint16_t s_calibPrintTimer = 0U;

#ifdef SENSOR_KTH5502
static int32_t s_calibUnwrappedRaw = 0;
static int32_t s_calibWindowAnchor = 0;
static int32_t s_calibLastWindowMove = 0;
static uint8_t s_calibNoProgressWindows = 0U;
static uint8_t s_calibReadFailureCount = 0U;
static uint16_t s_calibSampleReference = 0U;
static int32_t s_calibSampleDeltaSum = 0;
static uint16_t s_calibSampleCount = 0U;
#elif defined(MT6701)
static uint16_t s_calibStableCount = 0U;
static uint16_t s_calibForwardRawCount = 0U;
static uint16_t s_calibReverseRawCount = 0U;
static float s_calibForwardDeg = 0.0f;
static float s_calibReverseDeg = 0.0f;
#endif

#define CALIB_PRINT_INTERVAL_MS 200U
#ifdef TEST_BUILD
#define SENSOR_CSV_PERIOD_MS 50U
#endif

static const char *CalibStateToString(CalibrationState_t state)
{
    switch (state)
    {
        case CALIB_STATE_IDLE:           return "IDLE";
#ifdef SENSOR_KTH5502
        case CALIB_STATE_LOWER_SEARCH:   return "LOWER_SEARCH";
        case CALIB_STATE_ZERO_SETTLE:    return "ZERO_SETTLE";
        case CALIB_STATE_ZERO_SAMPLE:    return "ZERO_SAMPLE";
#elif defined(MT6701)
        case CALIB_STATE_FORWARD_SETTLE: return "FWD_SETTLE";
        case CALIB_STATE_FORWARD_SEARCH: return "FWD_SEARCH";
        case CALIB_STATE_REVERSE_SETTLE: return "REV_SETTLE";
        case CALIB_STATE_REVERSE_SEARCH: return "REV_SEARCH";
#endif
        case CALIB_STATE_DONE:           return "DONE";
        default:                         return "UNKNOWN";
    }
}

static void DebugUartSendCalibStatus(uint16_t rawCount)
{
    DebugUartSendString("CALIB state=");
    DebugUartSendString(CalibStateToString(s_calibState));
    DebugUartSendString(" cycle=");
    DebugUartSendUint(s_calibCycleCount);
#ifdef SENSOR_KTH5502
    DebugUartSendString(" quiet=");
    DebugUartSendUint(s_calibNoProgressWindows);
    DebugUartSendString("/");
    DebugUartSendUint(KTH5502_CALIB_NO_PROGRESS_WINDOWS);
    DebugUartSendString(" windowMove=");
    DebugUartSendInt(s_calibLastWindowMove);
#elif defined(MT6701)
    DebugUartSendString(" stable=");
    DebugUartSendUint(s_calibStableCount);
    DebugUartSendString("/");
    DebugUartSendUint(CALIBRATION_STABLE_CYCLES);
#endif
    DebugUartSendString(" raw=");
    DebugUartSendUint(rawCount);
    DebugUartSendString(" rawDeg=");
    DebugUartSendFloatX100(((float)rawCount * 360.0f) /
                           (float)SENSOR_RAW_FULL_SCALE);
    DebugUartSendString(" lastRaw=");
    DebugUartSendUint(s_calibLastRaw);
#ifdef MT6701
    DebugUartSendString(" fwdRaw=");
    DebugUartSendUint(s_calibForwardRawCount);
    DebugUartSendString(" fwdDeg=");
    DebugUartSendFloatX100(s_calibForwardDeg);
    DebugUartSendString(" revRaw=");
    DebugUartSendUint(s_calibReverseRawCount);
    DebugUartSendString(" revDeg=");
    DebugUartSendFloatX100(s_calibReverseDeg);
#elif defined(SENSOR_KTH5502)
    DebugUartSendString(" samples=");
    DebugUartSendUint(s_calibSampleCount);
    DebugUartSendString("/");
    DebugUartSendUint(KTH5502_CALIB_ZERO_SAMPLE_CYCLES);
#endif
    DebugUartSendString(" pwm=");
    DebugUartSendInt(s_motor.actual_pwm);
    DebugUartSendLineEnd();
}

static float RawCountToDeg(uint16_t rawCount)
{
    return ((float)rawCount * 360.0f) / (float)SENSOR_RAW_FULL_SCALE;
}

#ifdef MT6701
static float SignedRawSpanDeg(float rawFromDeg, float rawToDeg)
{
    float delta = rawToDeg - rawFromDeg;

    while (delta > 180.0f)
    {
        delta -= 360.0f;
    }
    while (delta < -180.0f)
    {
        delta += 360.0f;
    }

    if (delta < 0.0f)
    {
        delta = -delta;
    }

    return delta;
}

static void CalibrationResetRuntime(void)
{
    s_calibCycleCount = 0U;
    s_calibStableCount = 0U;
    s_calibLastRaw = Mt6701GetLastRawCount();
}
#endif

static void CalibrationFail(void)
{
    motor_ctrl_emergency_stop(&s_motor);
    DebugUartSendString("CALIB failed state=");
    DebugUartSendString(CalibStateToString(s_calibState));
    DebugUartSendString(" cycle=");
    DebugUartSendUint(s_calibCycleCount);
    DebugUartSendLineEnd();
    s_calibResult = 2U;
    s_calibState = CALIB_STATE_IDLE;
    SystemStateSet(SYSTEM_STATE_STOPPED);
    CanServiceSendCalibrationResult(0U, 0.0f, 0.0f, 0.0f);
    CanServiceSendFeedback(&s_motor, CAN_CMD_CONFIG, MOTOR_STATUS_ERROR);
}

#ifdef TEST_BUILD
void
#else
static void
#endif
CalibrationStart(void)
{
    uint16_t rawCount = 0U;

    motor_ctrl_emergency_stop(&s_motor);
    s_calibResult = 0U;
#ifdef SENSOR_KTH5502
    s_calibReadFailureCount = 0U;
#elif defined(MT6701)
    Mt6701ClearAngleMap();
#endif
    if (Mt6701ReadAngleRaw(&rawCount) == 0U)
    {
        CalibrationFail();
        return;
    }

    s_calibLastRaw = rawCount;
    s_calibCycleCount = 0U;
    s_calibPrintTimer = 0U;
#ifdef SENSOR_KTH5502
    s_calibUnwrappedRaw = (int32_t)rawCount;
    s_calibWindowAnchor = s_calibUnwrappedRaw;
    s_calibLastWindowMove = 0;
    s_calibNoProgressWindows = 0U;
    s_calibSampleReference = 0U;
    s_calibSampleDeltaSum = 0;
    s_calibSampleCount = 0U;
    s_calibState = CALIB_STATE_LOWER_SEARCH;
    SystemStateSet(SYSTEM_STATE_RUNNING);
    motor_ctrl_set_speed(&s_motor, -CALIBRATION_PWM);

    DebugUartSendString("CALIB started direction=down pwm=");
    DebugUartSendInt(-CALIBRATION_PWM);
    DebugUartSendString(" raw=");
    DebugUartSendUint(rawCount);
#elif defined(MT6701)
    s_calibForwardRawCount = rawCount;
    s_calibReverseRawCount = rawCount;
    s_calibForwardDeg = RawCountToDeg(rawCount);
    s_calibReverseDeg = s_calibForwardDeg;
    s_calibStableCount = 0U;
    s_calibState = CALIB_STATE_FORWARD_SETTLE;
    SystemStateSet(SYSTEM_STATE_RUNNING);
    motor_ctrl_set_speed(&s_motor, CALIBRATION_PWM);

    DebugUartSendString("CALIB started raw=");
    DebugUartSendUint(rawCount);
    DebugUartSendString(" rawDeg=");
    DebugUartSendFloatX100(s_calibForwardDeg);
#endif
    DebugUartSendLineEnd();
}

#ifdef TEST_BUILD
uint8_t CalibrationIsRunning(void)
{
    return ((s_calibState != CALIB_STATE_IDLE) &&
            (s_calibState != CALIB_STATE_DONE)) ? 1U : 0U;
}

uint8_t CalibrationGetResult(void)
{
    return s_calibResult;
}
#endif

#ifdef MT6701
static uint8_t CalibrationRawIsStable(uint16_t rawCount)
{
    uint16_t diff;

    if (rawCount >= s_calibLastRaw)
    {
        diff = rawCount - s_calibLastRaw;
    }
    else
    {
        diff = s_calibLastRaw - rawCount;
    }

    s_calibLastRaw = rawCount;

    if (diff <= CALIBRATION_RAW_STABLE_THRESHOLD)
    {
        if (s_calibStableCount < 0xFFFFU)
        {
            s_calibStableCount++;
        }
    }
    else
    {  
        s_calibStableCount = 0U;
    }

    return (s_calibStableCount >= CALIBRATION_STABLE_CYCLES) ? 1U : 0U;
}
#endif

static void CalibrationUpdate(void)
{
    uint16_t rawCount = 0U;
#ifdef MT6701
    float rawDeg;
    float spanDeg;
#endif

    if (s_calibState == CALIB_STATE_IDLE)
    {
        return;
    }

    if (Mt6701ReadAngleRaw(&rawCount) == 0U)
    {
#ifdef SENSOR_KTH5502
        if (s_calibReadFailureCount < 0xFFU)
        {
            s_calibReadFailureCount++;
        }
        DebugUartSendString("CALIB sensor retry err=");
        DebugUartSendUint(s_calibReadFailureCount);
        DebugUartSendString("/");
        DebugUartSendUint(SENSOR_ERROR_THRESHOLD);
        DebugUartSendLineEnd();
        if (s_calibReadFailureCount < SENSOR_ERROR_THRESHOLD)
        {
            return;
        }
#endif
        CalibrationFail();
        return;
    }
#ifdef SENSOR_KTH5502
    s_calibReadFailureCount = 0U;
#endif

    s_calibCycleCount++;
#ifdef MT6701
    if (s_calibCycleCount > CALIBRATION_MAX_CYCLES)
    {
        CalibrationFail();
        return;
    }
#endif

    s_calibPrintTimer += CONTROL_LOOP_MS;
    if (s_calibPrintTimer >= CALIB_PRINT_INTERVAL_MS)
    {
        DebugUartSendCalibStatus(rawCount);
        s_calibPrintTimer = 0U;
    }

    switch (s_calibState)
    {
#ifdef SENSOR_KTH5502
        case CALIB_STATE_LOWER_SEARCH:
        {
            int16_t step = (int16_t)(rawCount - s_calibLastRaw);

            s_calibUnwrappedRaw += (int32_t)step;
            s_calibLastRaw = rawCount;

            if ((s_calibCycleCount % KTH5502_CALIB_CHECK_WINDOW_CYCLES) == 0U)
            {
                int32_t movement = s_calibUnwrappedRaw - s_calibWindowAnchor;
                if (movement < 0)
                {
                    movement = -movement;
                }
                s_calibLastWindowMove = movement;
                s_calibWindowAnchor = s_calibUnwrappedRaw;

                if (movement <= (int32_t)KTH5502_CALIB_NO_PROGRESS_COUNTS)
                {
                    if (s_calibNoProgressWindows < 0xFFU)
                    {
                        s_calibNoProgressWindows++;
                    }
                }
                else
                {
                    s_calibNoProgressWindows = 0U;
                }
            }

            if ((s_calibCycleCount >= KTH5502_CALIB_MIN_SEARCH_CYCLES) &&
                (s_calibNoProgressWindows >= KTH5502_CALIB_NO_PROGRESS_WINDOWS))
            {
                motor_ctrl_set_speed(&s_motor, 0);
                s_calibCycleCount = 0U;
                s_calibState = CALIB_STATE_ZERO_SETTLE;
            }
            else if (s_calibCycleCount >= KTH5502_CALIB_MAX_SEARCH_CYCLES)
            {
                DebugUartSendString("CALIB timeout finding lower limit");
                DebugUartSendLineEnd();
                CalibrationFail();
                return;
            }
            break;
        }

        case CALIB_STATE_ZERO_SETTLE:
            s_calibLastRaw = rawCount;
            if (s_calibCycleCount >= KTH5502_CALIB_ZERO_SETTLE_CYCLES)
            {
                s_calibCycleCount = 0U;
                s_calibSampleReference = 0U;
                s_calibSampleDeltaSum = 0;
                s_calibSampleCount = 0U;
                s_calibState = CALIB_STATE_ZERO_SAMPLE;
            }
            break;

        case CALIB_STATE_ZERO_SAMPLE:
            if (s_calibSampleCount == 0U)
            {
                s_calibSampleReference = rawCount;
            }
            s_calibSampleDeltaSum +=
                (int32_t)(int16_t)(rawCount - s_calibSampleReference);
            s_calibSampleCount++;
            s_calibLastRaw = rawCount;

            if (s_calibSampleCount >= KTH5502_CALIB_ZERO_SAMPLE_CYCLES)
            {
                calib_storage_zero_t zero;
                int32_t averageDelta =
                    s_calibSampleDeltaSum / (int32_t)s_calibSampleCount;
                uint16_t zeroRaw =
                    (uint16_t)((int32_t)s_calibSampleReference + averageDelta);

                zero.zero_raw = zeroRaw;
                zero.raw_direction = KTH5502_RAW_DIRECTION;
                zero.reserved = 0U;
                zero.raw_full_scale = BOARD_KTH5502_FULL_SCALE;

                if (CalibStorageSaveZero(&zero) == 0U)
                {
                    DebugUartSendString("CALIB failed saving zero to flash");
                    DebugUartSendLineEnd();
                    CalibrationFail();
                    return;
                }
                if (Mt6701SetZeroOffset(zeroRaw, KTH5502_RAW_DIRECTION) == 0U)
                {
                    CalibrationFail();
                    return;
                }

                CanServiceSendCalibrationLimit(1U, RawCountToDeg(zeroRaw), zeroRaw);
                CanServiceSendCalibrationResult(1U, 0.0f, 0.0f, 0.0f);
                CanServiceSendFeedback(&s_motor, CAN_CMD_CONFIG, MOTOR_STATUS_IDLE);
                SystemStateSet(SYSTEM_STATE_STOPPED);
                s_calibResult = 1U;
                s_calibState = CALIB_STATE_DONE;

                DebugUartSendString("CALIB done zero_raw=");
                DebugUartSendUint(zeroRaw);
                DebugUartSendString(" direction=");
                DebugUartSendInt(KTH5502_RAW_DIRECTION);
                DebugUartSendLineEnd();
            }
            break;
#elif defined(MT6701)
        case CALIB_STATE_FORWARD_SETTLE:
            if (s_calibCycleCount >= CALIBRATION_SETTLE_CYCLES)
            {
                CalibrationResetRuntime();
                s_calibState = CALIB_STATE_FORWARD_SEARCH;
            }
            break;

        case CALIB_STATE_FORWARD_SEARCH:
            if (CalibrationRawIsStable(rawCount) != 0U)
            {
                s_calibForwardRawCount = rawCount;
                s_calibForwardDeg = RawCountToDeg(rawCount);
                CanServiceSendCalibrationLimit(0U, s_calibForwardDeg, s_calibForwardRawCount);
                motor_ctrl_set_speed(&s_motor, -CALIBRATION_PWM);
                CalibrationResetRuntime();
                s_calibState = CALIB_STATE_REVERSE_SETTLE;
            }
            break;

        case CALIB_STATE_REVERSE_SETTLE:
            if (s_calibCycleCount >= CALIBRATION_SETTLE_CYCLES)
            {
                CalibrationResetRuntime();
                s_calibState = CALIB_STATE_REVERSE_SEARCH;
            }
            break;

        case CALIB_STATE_REVERSE_SEARCH:
            if (CalibrationRawIsStable(rawCount) != 0U)
            {
                s_calibReverseRawCount = rawCount;
                s_calibReverseDeg = RawCountToDeg(rawCount);
                CanServiceSendCalibrationLimit(1U, s_calibReverseDeg, s_calibReverseRawCount);
                motor_ctrl_emergency_stop(&s_motor);

                rawDeg = s_calibReverseDeg;
                /* Anchor the map by DIRECTION, not raw value: the reverse end
                 * stop (reached by -PWM) is always mapped angle 0 (height 0) and
                 * the forward end stop (reached by +PWM) is always the max (height
                 * 254). Mt6701SetAngleMap carries the signed raw span, so whether
                 * the sensor/magnet were installed with forward_raw > reverse_raw
                 * or the reverse, increasing height always drives the same physical
                 * way (rotor outward). Both raw orderings are unit-tested. */
                if (Mt6701SetAngleMap(s_calibReverseDeg, s_calibForwardDeg,
                                       ANGLE_CALIB_MIN_DEG, ANGLE_CALIB_MAX_DEG) == 0U)
                {
                    CalibrationFail();
                    return;
                }
                {
                    calib_storage_map_t map;
                    map.raw_at_min_deg = s_calibReverseDeg;
                    map.raw_at_max_deg = s_calibForwardDeg;
                    map.mapped_min_deg = ANGLE_CALIB_MIN_DEG;
                    map.mapped_max_deg = ANGLE_CALIB_MAX_DEG;
                    (void)CalibStorageSave(&map);
                }
                spanDeg = SignedRawSpanDeg(rawDeg, s_calibForwardDeg);
                CanServiceSendCalibrationResult(1U, s_calibReverseDeg, s_calibForwardDeg, spanDeg);
                CanServiceSendFeedback(&s_motor, CAN_CMD_CONFIG, MOTOR_STATUS_IDLE);
                SystemStateSet(SYSTEM_STATE_STOPPED);
                s_calibResult = 1U;
                s_calibState = CALIB_STATE_DONE;

                DebugUartSendString("CALIB done fwdDeg=");
                DebugUartSendFloatX100(s_calibForwardDeg);
                DebugUartSendString(" revDeg=");
                DebugUartSendFloatX100(s_calibReverseDeg);
                DebugUartSendString(" span=");
                DebugUartSendFloatX100(spanDeg);
                DebugUartSendLineEnd();
            }
            break;
#endif

        case CALIB_STATE_DONE:
            s_calibState = CALIB_STATE_IDLE;
            break;

        default:
            CalibrationFail();
            break;
    }
}

#ifdef WITH_BOOTLOADER
/* Reboot into the CAN bootloader for a firmware-over-CAN update. Writes the
 * BKP magic (survives the soft reset; consumed by the bootloader) plus this
 * node's enumerated id (so the bootloader can target per-node OTA without the
 * id being stored in flash), then issues SYSRESETREQ. Does not return. */
static void RebootToBootloader(void)
{
    volatile uint32_t drain;

    motor_ctrl_emergency_stop(&s_motor);
    BoardSetMotorPhase(0U);

    RCM_EnableAPB1PeriphClock(RCM_APB1_PERIPH_PMU | RCM_APB1_PERIPH_BAKR);
    PMU_EnableBackupAccess();
    BAKPR_ConfigBackupRegister(BAKPR_DATA1, OTA_BKP_MAGIC);
    BAKPR_ConfigBackupRegister(BAKPR_DATA2, (uint16_t)NodeIdGet());

    DebugUartSendString("Rebooting into CAN bootloader for OTA");
    DebugUartSendLineEnd();
    for (drain = 0U; drain < 400000U; drain++) { }   /* let UART FIFO flush */

    NVIC_SystemReset();
}
#endif

#ifdef TEST_BUILD
void
#else
static void
#endif
ProcessCanCommand(const CanCommandFrame_t *cmd)
{
    if ((cmd == NULL) || (!cmd->valid))
    {
        return;
    }

    DebugUartSendString("Process CAN: ");
    DebugUartSendCommandSummary(cmd);
    ControlProtectionSetCommandTimestamp(SystemStateGetUptimeMs());

    switch (cmd->base_mode)
    {
        case CAN_CMD_QUERY:
            DebugUartSendString("CAN action=query");
            DebugUartSendLineEnd();
            CanServiceSendFeedback(&s_motor, CAN_CMD_QUERY, s_motor.status_code);
            break;

        case CAN_CMD_ESTOP:
            DebugUartSendString("CAN action=estop");
            DebugUartSendLineEnd();
            if (s_calibState != CALIB_STATE_IDLE)
            {
                DebugUartSendString("Estop interrupted calibration");
                DebugUartSendLineEnd();
                CalibrationFail();
            }
            motor_ctrl_emergency_stop(&s_motor);
            SystemStateSet(SYSTEM_STATE_STOPPED);
            CanServiceSendFeedback(&s_motor, CAN_CMD_ESTOP, s_motor.status_code);
            break;

        case CAN_CMD_CONTROL:
            DebugUartSendString("CAN action=control target_angle=");
            DebugUartSendFloatX100(cmd->target_angle);
            DebugUartSendString(" speed_limit=");
            DebugUartSendInt(cmd->value);
            DebugUartSendLineEnd();
            if (s_calibState != CALIB_STATE_IDLE)
            {
                DebugUartSendString("Control interrupted calibration");
                DebugUartSendLineEnd();
                CalibrationFail();
            }
            /* Stall recovery: every motion command re-arms the current-based
             * stall detector (fresh anchor + grace), so a node that stopped on
             * a stall fault always accepts and executes the next command
             * instead of instantly re-tripping on the stale jam window.
             * motor_ctrl_set_target below does the same for the controller's
             * own detector (clears fault_latched, stall_counter, anchor). */
            ControlProtectionOnMotionCommand();
            motor_ctrl_set_target(&s_motor, cmd->sub_mode, cmd->target_angle, cmd->value);
            DebugUartSendString("Motor target set status=");
            DebugUartSendUint(s_motor.status_code);
            DebugUartSendString(" target=");
            DebugUartSendFloatX100(s_motor.target_angle);
            DebugUartSendString(" set_speed=");
            DebugUartSendInt(s_motor.set_speed);
            DebugUartSendString(" actual_pwm=");
            DebugUartSendInt(s_motor.actual_pwm);
            DebugUartSendLineEnd();
            SystemStateSet(SYSTEM_STATE_RUNNING);
            break;

        case CAN_CMD_CONFIG:
            DebugUartSendString("CAN action=config ext=");
            DebugUartSendHex8(cmd->config_ext_cmd);
            DebugUartSendString(" pwm=");
            DebugUartSendUint(cmd->config_pwm);
            DebugUartSendString(" timeout_s=");
            DebugUartSendUint(cmd->config_timeout_s);
            DebugUartSendString(" report_s=");
            DebugUartSendUint(cmd->config_report_s);
            DebugUartSendLineEnd();
#ifdef WITH_BOOTLOADER
            if (cmd->config_ext_cmd == CAN_CONFIG_CMD_REBOOT_BOOTLOADER)
            {
                RebootToBootloader();   /* does not return */
            }
            if (cmd->config_ext_cmd == CAN_CONFIG_CMD_UPDATE_BOOTLOADER)
            {
                volatile uint32_t drain;

                /* Phase B of a combined firmware update: receive a new
                 * bootloader image over CAN and flash the boot region. Stop the
                 * motor, flush the log, then hand off to the blocking receiver
                 * (resets on a verified image, returns here on abort/timeout). */
                motor_ctrl_emergency_stop(&s_motor);
                BoardSetMotorPhase(0U);
                SystemStateSet(SYSTEM_STATE_STOPPED);
                DebugUartSendString("CONFIG update bootloader: receiving boot region over CAN");
                DebugUartSendLineEnd();
                for (drain = 0U; drain < 400000U; drain++) { }  /* flush UART */
                BootloaderUpdateReceive();
                DebugUartSendString("Bootloader update aborted/timed out; app resumed");
                DebugUartSendLineEnd();
                break;
            }
#endif
            if (cmd->config_ext_cmd == CAN_CONFIG_CMD_CALIBRATE)
            {
                CalibrationStart();
                break;
            }
            if (cmd->config_ext_cmd == CAN_CONFIG_CMD_REPORT_VERSION)
            {
                CanServiceSendAppVersion();
                break;
            }
            if ((cmd->config_pwm > 0U) && (cmd->config_pwm <= PWM_SPEED_LIMIT))
            {
                s_motor.min_pwm = cmd->config_pwm;
            }
            if (cmd->config_timeout_s > 0U)
            {
                s_motor.timeout_ms = (int)cmd->config_timeout_s * 1000;
            }
            if (cmd->config_report_s > 0U)
            {
                s_motor.report_ms = (int)cmd->config_report_s * 1000;
            }
            break;

        default:
            break;
    }
}

static void CheckAndReportSensorError(void)
{
    bool reported = (s_sensorErrorReported != 0U);

    if (SensorErrorReportUpdate(Mt6701GetErrorCount(), SENSOR_ERROR_THRESHOLD, &reported))
    {
        CanServiceSendFeedback(&s_motor, CAN_CMD_QUERY, MOTOR_STATUS_SENSOR_ERROR);
    }
    s_sensorErrorReported = reported ? 1U : 0U;
}

#ifndef HALLER_TEST
static void DebugPrintSensorRaw(void)
{
    uint16_t rawCount = 0U;
    uint8_t ok;

    ok = Mt6701ReadAngleRaw(&rawCount);
    if (ok != 0U)
    {
#ifdef SENSOR_KTH5502
        DebugUartSendString("KTH5502 raw=");
#elif defined(MT6701)
        DebugUartSendString("MT6701 raw=");
#endif
        DebugUartSendUint(rawCount);
        DebugUartSendString(" angle_x100=");
        DebugUartSendUint(((uint32_t)rawCount * 36000U) /
                          (uint32_t)SENSOR_RAW_FULL_SCALE);
        DebugUartSendString(" err=");
        DebugUartSendUint(Mt6701GetErrorCount());
        DebugUartSendLineEnd();
    }
    else
    {
#ifdef SENSOR_KTH5502
        DebugUartSendString("KTH5502 read_failed last_raw=");
#elif defined(MT6701)
        DebugUartSendString("MT6701 read_failed last_raw=");
#endif
        DebugUartSendUint(Mt6701GetLastRawCount());
        DebugUartSendString(" err=");
        DebugUartSendUint(Mt6701GetErrorCount());
        DebugUartSendLineEnd();
    }

}
#endif

#ifdef HALLER_TEST
static void DebugUartSendSensorCsvHeader(void)
{
    DebugUartSendString("raw,angle_deg,i2c_ok,err,crc,status");
    DebugUartSendLineEnd();
}

static void DebugUartSendSensorCsv(float angle)
{
    DebugUartSendUint(Mt6701GetLastRawCount());
    DebugUartSendChar(',');
    DebugUartSendFloatX100(angle);
    DebugUartSendChar(',');
    DebugUartSendUint(Mt6701GetLastReadOk());
    DebugUartSendChar(',');
    DebugUartSendUint(Mt6701GetErrorCount());
    DebugUartSendChar(',');
    DebugUartSendUint(Mt6701GetLastCrcOk());
    DebugUartSendChar(',');
    DebugUartSendUint(Mt6701GetLastStatus());
    DebugUartSendLineEnd();
}
#endif

static void RunControlLoop(void)
{
    static uint32_t reportTimer = 0U;
    static uint32_t debugPrintTimer = 0U;
    static uint8_t ledBlinkTimer = 0U;
    float nowAngle;

#ifndef TEST_BUILD
    /* Production UART fallback: TEST_BUILD uses test_shell's IRQ-driven parser. */
    DebugUartProcessRx();
#endif

#ifdef TEST_BUILD
    /* Drain UART1 RX, dispatch any complete shell commands. Non-blocking. */
    TestShellPoll();
#endif

    CanServiceCheckBusHealth();
    CanServicePoll();

    {
        CanCommandFrame_t cmd;
        while (CanServiceReceiveCommand(&cmd))
        {
            DebugUartSendString("CAN RX valid frame");
            DebugUartSendLineEnd();
            GPIO_SetBit(GPIOB, BOARD_LED_PIN);
            ledBlinkTimer = LED_BLINK_DURATION;
            ProcessCanCommand(&cmd);
        }
    }

    nowAngle = motor_ctrl_get_angle();

#ifdef HALLER_TEST
    debugPrintTimer += CONTROL_LOOP_MS;
    if (debugPrintTimer >= SENSOR_CSV_PERIOD_MS)
    {
        DebugUartSendSensorCsv(nowAngle);
        debugPrintTimer = 0U;
    }
#else
    debugPrintTimer += CONTROL_LOOP_MS;
    if (debugPrintTimer >= 500U)
    {
        DebugPrintSensorRaw();
        DebugUartSendRuntimeStatus(nowAngle);
        debugPrintTimer = 0U;
    }
#endif

    if (s_calibState != CALIB_STATE_IDLE)
    {
        CalibrationUpdate();
        return;
    }

    if (s_motor.status_code != MOTOR_STATUS_RUNNING && s_motor.actual_pwm != 0)
    {
        DebugUartSendString("Idle pwm residue cleared pwm=");
        DebugUartSendInt(s_motor.actual_pwm);
        DebugUartSendLineEnd();
        motor_ctrl_set_speed(&s_motor, 0);
    }

    CheckAndReportSensorError();

    /* Current-based protection (hardware spec V1.4): overcurrent >=1.0A for
     * 200ms, and stall >=0.8A with the shaft frozen for 500ms. Reached only
     * outside calibration (which intentionally drives into the end stops).
     * The angle is passed in CENTI-degrees (x100): with whole-degree resolution
     * a slow move — every move's static-friction break-away, which on this motor
     * also draws near-stall current — failed to cross an integer degree within
     * 500ms and tripped a FALSE stall. Centi-degrees + net-progress tracking
     * (see control_protection.c) make "frozen" mean truly not moving.
     *
     * Skip during the startup/kick phase (first STARTUP_PHASE_MS + kick time)
     * to avoid tripping on the intentional high-current burst that breaks
     * static friction. Calibration is handled separately (no motor_ctrl_update
     * involved), so is_startup_phase is only true during motor moves. */
    if ((s_calibState == CALIB_STATE_IDLE) && s_motor.is_startup_phase)
    {
        ControlProtectionSetCommandTimestamp(SystemStateGetUptimeMs());
    }
    else
    {
        uint16_t currentMa = AdcServiceReadMotorCurrentMilliAmp();
        uint16_t angleCenti = (nowAngle > 0.0f) ? (uint16_t)(nowAngle * 100.0f) : 0U;

        ControlProtectionUpdate(currentMa, angleCenti);

        if ((s_motor.status_code == MOTOR_STATUS_RUNNING) &&
            ((ControlProtectionIsOverCurrent() != 0U) ||
             (ControlProtectionIsStall() != 0U)))
        {
            uint8_t reason = (ControlProtectionIsOverCurrent() != 0U)
                                 ? MOTOR_FAULT_OVERCURRENT
                                 : MOTOR_FAULT_STALL;

            motor_ctrl_force_fault(&s_motor, reason);
            ControlProtectionClear();
            SystemStateSet(SYSTEM_STATE_FAULT);
            CanServiceSendFeedback(&s_motor, CAN_CMD_QUERY, MOTOR_STATUS_ERROR);

            DebugUartSendString("Current protection trip reason=");
            DebugUartSendUint(reason);
            DebugUartSendString(" current_mA=");
            DebugUartSendUint(currentMa);
            DebugUartSendString(" angle=");
            DebugUartSendFloatX100(nowAngle);
            DebugUartSendLineEnd();
        }
    }

    if (motor_ctrl_update(&s_motor, nowAngle))
    {
        CanServiceSendFeedback(&s_motor, CAN_CMD_QUERY, s_motor.status_code);
        if (s_motor.status_code == MOTOR_STATUS_ERROR)
        {
            DebugUartSendString("Motor controller entered ERROR reason=");
            DebugUartSendUint(s_motor.fault_reason);
            DebugUartSendString(" pwm=");
            DebugUartSendInt(s_motor.actual_pwm);
            DebugUartSendLineEnd();
            SystemStateSet(SYSTEM_STATE_FAULT);
        }
    }

    if (s_motor.status_code == MOTOR_STATUS_ARRIVED)
    {
        SystemStateSet(SYSTEM_STATE_STOPPED);
    }

    reportTimer += CONTROL_LOOP_MS;

    if (ledBlinkTimer > 0U)
    {
        ledBlinkTimer--;
        if (ledBlinkTimer == 0U)
        {
            GPIO_ResetBit(GPIOB, BOARD_LED_PIN);
        }
    }

    if (reportTimer >= (uint32_t)s_motor.report_ms)
    {
        CanServiceSendFeedback(&s_motor, CAN_CMD_QUERY, s_motor.status_code);
        reportTimer = 0U;
    }
}

#ifdef MT6701_DIAG
/* MT6701 bring-up diagnostic. Runs forever instead of the control loop (motor +
 * CAN are never started, so it is safe on the bench). Once per second it prints
 * the idle SDA/SCL line levels, an I2C address scan, and the raw angle-register
 * bytes — enough to tell "SDA stuck low" from "device absent" from "device OK".
 * Enable with -DMT6701_DIAG (CMake option MT6701_DIAG=ON). */
static void Mt6701DiagLoop(void)
{
#ifndef VOFA_STREAM
    uint8_t idle;
    uint8_t count;
    uint8_t a;

    DebugUartSendString("=== SENSOR DIAG (motor+CAN disabled) software I2C addr=");
#ifdef SENSOR_KTH5502
    DebugUartSendString("0x6A KTH5502");
#elif defined(MT6701)
    DebugUartSendString("0x06 MT6701");
#endif
    DebugUartSendString(" ===");
    DebugUartSendLineEnd();

    /* One-time bus health + I2C address scan. */
    idle = Mt6701DebugIdleLines();
    DebugUartSendString("idle SDA=");
    DebugUartSendUint((idle & 0x01U) ? 1U : 0U);
    DebugUartSendString(" SCL=");
    DebugUartSendUint((idle & 0x02U) ? 1U : 0U);
    DebugUartSendString("  (healthy bus = 1 1)");
    DebugUartSendLineEnd();

    DebugUartSendString("i2c scan ack:");
    count = 0U;
    for (a = 1U; a < 0x78U; a++)
    {
        if (Mt6701DebugProbeAddr(a) != 0U)
        {
            DebugUartSendString(" ");
            DebugUartSendHex8(a);
            count++;
        }
    }
    if (count == 0U)
    {
        DebugUartSendString(" none");
    }
    DebugUartSendString("  n=");
    DebugUartSendUint(count);
    DebugUartSendLineEnd();
    DebugUartSendString("--- streaming raw angle @ ~50ms; sweep the rotor ---");
    DebugUartSendLineEnd();
#endif

    /* Fast stream of the production read path so we can watch it track. */
    for (;;)
    {
        uint16_t raw = 0U;
        uint8_t ok = Mt6701ReadAngleRaw(&raw);

#ifdef VOFA_STREAM
        DebugUartSendUint(raw);
        DebugUartSendChar(',');
        DebugUartSendFloatX100(Mt6701GetLastRawDeg());
        DebugUartSendChar(',');
        DebugUartSendUint(Mt6701GetLastMagnitude());
        DebugUartSendChar(',');
        DebugUartSendUint(ok);
        DebugUartSendChar(',');
        DebugUartSendUint(Mt6701GetErrorCount());
        DebugUartSendChar(',');
        DebugUartSendUint(Mt6701GetLastCrcOk());
        DebugUartSendChar(',');
        DebugUartSendUint(Mt6701GetLastStatus());
        DebugUartSendLineEnd();
#else
        DebugUartSendString("raw=");
        DebugUartSendUint(raw);
        DebugUartSendString(" angle=");
        DebugUartSendFloatX100(Mt6701GetLastRawDeg());
        DebugUartSendString(" mag=");
        DebugUartSendUint(Mt6701GetLastMagnitude());
        DebugUartSendString(" ok=");
        DebugUartSendUint(ok);
        DebugUartSendString(" err=");
        DebugUartSendUint(Mt6701GetErrorCount());
        DebugUartSendString(" crc=");
        DebugUartSendUint(Mt6701GetLastCrcOk());
        DebugUartSendString(" status=");
        DebugUartSendHex8(Mt6701GetLastStatus());
        DebugUartSendLineEnd();
#endif

        SystemTickDelayMs(50U);
    }
}
#endif /* MT6701_DIAG */

int main(void)
{
    uint8_t needBootCalib = 0U;

#ifdef WITH_BOOTLOADER
    /* Relocate the vector table: this image runs behind the 16 KB bootloader.
     * SystemInit() (just ran from the startup code) set VTOR to 0x08000000,
     * so it must be corrected here before any interrupt is enabled. */
    SCB->VTOR = OTA_APP_BASE;
#endif

    SystemClockConfig();
    SystemTickInit();
    CanServiceBootTickStart();

    BoardGpioInit();
    DebugUartInit();

#ifdef MT6701_DIAG
    Mt6701Init();
    Mt6701DiagLoop();   /* never returns; CAN/motor are never started */
#endif

    BoardCanInit();

    /* Init the node-id module (reads the chip UID, starts UNSET). The id itself
     * is assigned at runtime by the ESP32 master over CAN — the slave is passive
     * and ignores motor commands until provisioned (see can_service.c). */
    NodeIdInit();

    BoardPwmInit();
    AdcServiceInit();
    Mt6701Init();
    {
#ifdef SENSOR_KTH5502
        calib_storage_zero_t zero;
        if ((CalibStorageLoadZero(&zero) != 0U) &&
            (zero.raw_direction == KTH5502_RAW_DIRECTION) &&
            (zero.raw_full_scale == BOARD_KTH5502_FULL_SCALE) &&
            (Mt6701SetZeroOffset(zero.zero_raw, zero.raw_direction) != 0U))
        {
            /* Valid KTH5502 native zero restored from the v2 record. */
        }
        else
        {
#ifdef TEST_BUILD
            Mt6701ClearAngleMap();
#else
            needBootCalib = 1U;
#endif
        }
#elif defined(MT6701)
        calib_storage_map_t map;
        if ((CalibStorageLoad(&map) != 0U) &&
            (map.mapped_min_deg == ANGLE_CALIB_MIN_DEG) &&
            (map.mapped_max_deg == ANGLE_CALIB_MAX_DEG))
        {
            (void)Mt6701SetAngleMap(map.raw_at_min_deg, map.raw_at_max_deg,
                                    map.mapped_min_deg, map.mapped_max_deg);
        }
        else
        {
            /* No valid stored calibration -> run a first-time limit sweep at boot. */
#ifdef TEST_BUILD
            Mt6701ClearAngleMap();
#else
            needBootCalib = 1U;
#endif
        }
#endif
    }
    CanServiceInit();
    SystemStateInit();
    ControlProtectionInit();
    motor_ctrl_init(&s_motor);
    motor_ctrl_set_speed(&s_motor, 0);

    BoardSetMotorPhase(0U);
    GPIO_SetBit(GPIOA, BOARD_DRV_SLEEP_PIN);
    GPIO_SetBit(GPIOB, BOARD_LED_PIN);

    DebugUartSendString("Node init done id=");
    DebugUartSendUint(NodeIdGet());
    DebugUartSendString(" nsleep=PA7 high can=50k uart=115200 current_check=on");
    DebugUartSendLineEnd();

#ifdef TEST_BUILD
    TestShellInit(&s_motor);
#endif
#ifdef HALLER_TEST
    DebugUartSendSensorCsvHeader();
#endif

    if (needBootCalib != 0U)
    {
        /* Driver is now awake (nSLEEP high). Kick off the non-blocking
         * calibration state machine; the main loop drives it to completion.
         * On failure CalibrationFail() stops the motor and reports over CAN. */
        DebugUartSendString("No stored calibration, starting boot calibration");
        DebugUartSendLineEnd();
        CalibrationStart();
    }
#ifdef TEST_BUILD
    else if (Mt6701AngleMapIsValid() == 0U)
    {
        DebugUartSendString("No valid calibration, send CALIB over UART");
        DebugUartSendLineEnd();
    }
#endif

    while (1)
    {
        RunControlLoop();
        SystemTickDelayMs(CONTROL_LOOP_MS);
    }
}
