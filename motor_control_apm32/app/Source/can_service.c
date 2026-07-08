#include "can_service.h"
#include "app_config.h"
#include "board_config.h"
#include "board_driver.h"
#include "sensor_mt6701.h"
#include "adc_service.h"
#include "system_state.h"
#include "system_tick.h"
#include "control_protection.h"
#include "node_id.h"
#include "apm32f10x_can.h"
#include "apm32f10x_gpio.h"
#include <math.h>

    // #include "apm32f10x_usart.h"

    // /* Temporary debug print for CAN enum diagnosis. */
    // static void CanDbgPrint(const char *msg)
    // {
    //     const char *p = msg;
    //     while (*p != '\0')
    //     {
    //         while (USART_ReadStatusFlag(USART1, USART_FLAG_TXBE) == RESET) { }
    //         USART_TxData(USART1, (uint16_t)*p);
    //         p++;
    //     }
    // }

static CAN_RxMessage_T s_pendingRx;
static uint8_t s_hasPendingRx = 0U;
static uint8_t s_subMode = 0U;

#if 0
#define CAN_RAW_ECHO_TEST_EXT_CMD 0xEEU

static bool CanServiceIsRawEchoTestFrame(const CAN_RxMessage_T *rx)
{
    uint8_t i;

    if (rx == NULL)
    {
        return false;
    }

    /*
     * 台架专用“原样回显”保护：
     * 只允许这一条无动作测试帧触发 echo：
     *   ID 0x000, DLC 8, Data 02 00 00 00 EE 00 00 00
     * 这样能验证 APM CAN RX -> MCU -> CAN TX -> 收发器 -> 总线链路，
     * 又不会把运动、急停、标定、OTA、枚举帧反弹到总线上。
     */
    if ((rx->typeID != CAN_TYPEID_STD) ||
        (rx->remoteTxReq != CAN_RTXR_DATA) ||
        (rx->stdID != MASTER_CAN_ID) ||
        (rx->dataLengthCode != 8U))
    {
        return false;
    }

    if ((rx->data[0] != CAN_CMD_CONFIG) ||
        (rx->data[1] != BROADCAST_ID) ||
        (rx->data[4] != CAN_RAW_ECHO_TEST_EXT_CMD))
    {
        return false;
    }

    for (i = 2U; i < 8U; i++)
    {
        if ((i != 4U) && (rx->data[i] != 0U))
        {
            return false;
        }
    }

    return true;
}

static void CanServiceRawEchoIfRequested(const CAN_RxMessage_T *rx)
{
    CAN_TxMessage_T txMsg;
    uint8_t i;

    if (!CanServiceIsRawEchoTestFrame(rx))
    {
        return;
    }

    /*
     * “完全一致”指同一个标准 ID、同一个 DLC、同 8 字节数据重新发送一帧。
     * CAN 控制器不能把已接收的物理帧直接倒放，只能由 MCU 读出后再发一帧
     * 内容完全相同的新帧。
     */
    txMsg.stdID = rx->stdID;
    txMsg.extID = rx->extID;
    txMsg.typeID = rx->typeID;
    txMsg.remoteTxReq = rx->remoteTxReq;
    txMsg.dataLengthCode = rx->dataLengthCode;
    for (i = 0U; i < rx->dataLengthCode; i++)
    {
        txMsg.data[i] = rx->data[i];
    }
    for (; i < 8U; i++)
    {
        txMsg.data[i] = 0U;
    }

    (void)CAN_TxMessage(CAN1, &txMsg);
}
#endif

static uint8_t CanSendFrame(uint32_t stdId, const uint8_t *data, uint8_t len)
{
    CAN_TxMessage_T txMsg;
    uint8_t i;

    txMsg.stdID = stdId;
    txMsg.extID = 0U;
    txMsg.typeID = CAN_TYPEID_STD;
    txMsg.remoteTxReq = CAN_RTXR_DATA;
    txMsg.dataLengthCode = len;
    for (i = 0U; i < len; ++i)
    {
        txMsg.data[i] = data[i];
    }
    for (; i < 8U; ++i)
    {
        txMsg.data[i] = 0U;
    }

    return CAN_TxMessage(CAN1, &txMsg);
}

#ifdef CAN_RAW_ECHO_DEBUG
#define CAN_RAW_DEBUG_TX_PERIOD_MS 1000U
#define CAN_RAW_DEBUG_TX_PAYLOAD   0x05U
#define CAN_RAW_DEBUG_LED_MS       ((uint32_t)LED_BLINK_DURATION * (uint32_t)CONTROL_LOOP_MS)
#define CAN_TX_NO_MAILBOX          3U

static void CanServiceRawDebugPoll(void)
{
    static uint8_t s_started = 0U;
    static uint8_t s_ledOn = 0U;
    static uint32_t s_lastTxMs = 0U;
    static uint32_t s_ledOffDueMs = 0U;
    uint8_t payload[1] = { CAN_RAW_DEBUG_TX_PAYLOAD };
    uint32_t now = SystemTickGetMs();

    if ((s_ledOn != 0U) && ((int32_t)(now - s_ledOffDueMs) >= 0))
    {
        GPIO_ResetBit(GPIOB, BOARD_LED_PIN);
        s_ledOn = 0U;
    }

    if ((s_started == 0U) ||
        ((uint32_t)(now - s_lastTxMs) >= CAN_RAW_DEBUG_TX_PERIOD_MS))
    {
        uint8_t mailbox = CanSendFrame(0U, payload, 1U);
        s_lastTxMs = now;
        s_started = 1U;

        if (mailbox != CAN_TX_NO_MAILBOX)
        {
            GPIO_SetBit(GPIOB, BOARD_LED_PIN);
            s_ledOffDueMs = now + CAN_RAW_DEBUG_LED_MS;
            s_ledOn = 1U;
        }
    }
}
#else
static void CanServiceRawDebugPoll(void)
{
}
#endif

/* ---- Master-driven enumeration (slave side) ------------------------------
 * The slave is passive: the ESP32 master assigns the id. We answer roll-calls
 * and id offers with ENUM_ACK(id, uid), after a small uid-derived backoff so
 * concurrent answers from several boards do not collide on the bus. */

static uint8_t  s_ackPending = 0U;   /* an ENUM_ACK is scheduled               */
static uint8_t  s_ackId      = 0U;   /* id to report in the pending ACK        */
static uint32_t s_ackDueMs   = 0U;   /* when the pending ACK is due            */
static uint32_t s_ackSeq     = 0U;   /* per-schedule counter, varies the backoff */

/* ---- Boot-time tick counter for physical-position enumeration ----
 * s_tickStart:    captured once near the start of app boot.
 * s_tickLocked:   frozen when the first ENUM_POLL arrives (all nodes get
 *                 the broadcast simultaneously, so the tick delta reflects
 *                 power-on order: larger = powered earlier).
 * s_tickRunning:  1 while counting, 0 after the first POLL freezes the tick. */
static uint32_t s_tickStart   = 0U;
static uint32_t s_tickLocked  = 0U;
static uint8_t  s_tickRunning = 0U;

void CanServiceBootTickStart(void)
{
    if (s_tickRunning == 0U && s_tickLocked == 0U)
    {
        s_tickStart   = SystemTickGetMs();
        s_tickRunning = 1U;
    }
}

/* Send ENUM_ACK: [0]=id, [1..4]=uid LE32, [5..7]=boot_tick LE24. */
static void CanServiceSendEnumAck(uint8_t id, uint32_t uid)
{
    uint8_t d[8];
    d[0] = id;
    d[1] = (uint8_t)(uid & 0xFFU);
    d[2] = (uint8_t)((uid >> 8) & 0xFFU);
    d[3] = (uint8_t)((uid >> 16) & 0xFFU);
    d[4] = (uint8_t)((uid >> 24) & 0xFFU);
    d[5] = (uint8_t)(s_tickLocked & 0xFFU);
    d[6] = (uint8_t)((s_tickLocked >> 8) & 0xFFU);
    d[7] = (uint8_t)((s_tickLocked >> 16) & 0xFFU);
    CanSendFrame(CAN_STD_ID_ENUM_ACK, d, 8U);
}

/* Schedule an ENUM_ACK for `id` after a backoff, so several boards answering
 * the same POLL/OFFER stagger their replies instead of colliding on the bus.
 *
 * The backoff hashes the FULL chip UID together with a per-schedule counter:
 *  - using the full UID (not uid % spread) makes two boards whose UID low bits
 *    happen to match still land on different slots, and
 *  - mixing in s_ackSeq re-rolls the slot every cycle, so any pair that does
 *    collide on one cycle separates on a later one — the master then receives
 *    two distinct ACKs and relocates the duplicate. Without this, two boards
 *    sharing a fixed slot would collide forever and stay stuck on one id. */
static void CanServiceScheduleAck(uint8_t id)
{
    uint32_t h = NodeIdGetUid() ^ (s_ackSeq * 2654435761U);
    h ^= h >> 15;
    h *= 2246822519U;
    h ^= h >> 13;
    s_ackSeq++;

    s_ackPending = 1U;
    s_ackId      = id;
    s_ackDueMs   = SystemTickGetMs() + (h % NODE_ID_ENUM_ACK_SPREAD_MS);
}

/* Emit the scheduled ENUM_ACK once its backoff elapses. Polled from the main
 * loop via CanServicePoll(). */
static void CanServiceServiceAck(void)
{
    if ((s_ackPending != 0U) &&
        ((int32_t)(SystemTickGetMs() - s_ackDueMs) >= 0))
    {
        s_ackPending = 0U;
        CanServiceSendEnumAck(s_ackId, NodeIdGetUid());
    }
}

/* Handle a master enumeration frame. Returns true if the frame was an enum
 * frame (consumed, not a motor command). */
static bool CanServiceHandleEnum(const CAN_RxMessage_T *rx)
{
    if (rx->typeID != CAN_TYPEID_STD)
    {
        return false;
    }

    /* Roll-call: every node answers with its current id + uid.  A freshly
     * rebooted node is UNSET and reports id 0; the master can match the UID
     * against its previous roster and assign the old id immediately.
     * The broadcast POLL also freezes the boot-time tick counter on every
     * node simultaneously, so the accumulated tick reflects power-on order. */
    if (rx->stdID == CAN_STD_ID_ENUM_POLL)
    {
        /* Freeze tick on the first POLL received. */
        if (s_tickRunning != 0U)
        {
            s_tickLocked  = SystemTickGetMs() - s_tickStart;
            s_tickRunning = 0U;
        }
        uint8_t myId = NodeIdGet();
        if ((myId >= NODE_ID_MIN) && (myId <= NODE_ID_MAX))
        {
            CanServiceScheduleAck(myId);
        }
        else
        {
            CanServiceScheduleAck(NODE_ID_UNSET);
        }
        return true;
    }

    /* Offer: an UNSET node tentatively takes the offered id and acks. The
     * master confirms it, or relocates it later via ASSIGN on a collision. */
    if (rx->stdID == CAN_STD_ID_ENUM_OFFER)
    {
        uint8_t offered = (rx->dataLengthCode >= 1U) ? rx->data[0] : NODE_ID_UNSET;
        if ((NodeIdGet() == NODE_ID_UNSET) &&
            (offered >= NODE_ID_MIN) && (offered <= NODE_ID_MAX))
        {
            if ((s_ackPending != 0U) && (s_ackId == NODE_ID_UNSET))
            {
                return true;
            }
            NodeIdSet(offered);
            CanServiceScheduleAck(offered);
        }
        return true;
    }

    /* Assign: the master relocates a specific board (collision resolution).
     * Adopt the new id only if the frame targets our uid. */
    if (rx->stdID == CAN_STD_ID_ENUM_ASSIGN)
    {
        //CanDbgPrint("ENUM_RX ASSIGN\r\n");
        if (rx->dataLengthCode >= 5U)
        {
            uint8_t  newId  = rx->data[0];
            uint32_t target = (uint32_t)rx->data[1] | ((uint32_t)rx->data[2] << 8) |
                              ((uint32_t)rx->data[3] << 16) | ((uint32_t)rx->data[4] << 24);
            if ((target == NodeIdGetUid()) &&
                (newId >= NODE_ID_MIN) && (newId <= NODE_ID_MAX))
            {
                NodeIdSet(newId);
                CanServiceScheduleAck(newId);
            }
        }
        return true;
    }

    return false;
}

static void CanPackAngleX100(float angle, uint8_t *out)
{
    int32_t value = (int32_t)lroundf(angle * 100.0f);

    out[0] = (uint8_t)(value & 0xFF);
    out[1] = (uint8_t)((value >> 8) & 0xFF);
    out[2] = (uint8_t)((value >> 16) & 0xFF);
    out[3] = (uint8_t)((value >> 24) & 0xFF);
}

static void CanPackU16X100(float angle, uint8_t *out)
{
    float clamped = angle;
    uint16_t value;

    if (clamped < 0.0f)
    {
        clamped = 0.0f;
    }
    if (clamped > 360.0f)
    {
        clamped = 360.0f;
    }

    value = (uint16_t)lroundf(clamped * 100.0f);
    out[0] = (uint8_t)(value & 0xFF);
    out[1] = (uint8_t)((value >> 8) & 0xFF);
}

void CanServiceInit(void)
{
    /* Start the boot-time tick counter. The counter runs from early app boot until
     * the first ENUM_POLL broadcast freezes it. Because POLL is a broadcast
     * frame, every node freezes at the same instant — the accumulated tick
     * therefore reflects power-on order: larger tick = powered earlier. */
    CanServiceBootTickStart();

    /* RX is serviced by polling FIFO0 in CanServicePoll()/CanServiceReceiveCommand().
     * Do NOT enable CAN_INT_F0MP here: there is no USBD1_LP_CAN1_RX0_IRQHandler and
     * the NVIC line is left disabled, so enabling it only adds a latent footgun. */
}

void CanServiceCheckBusHealth(void)
{
    if (CAN_ReadStatusFlag(CAN1, CAN_FLAG_ERRP) != RESET)
    {
        CAN_Reset(CAN1);
        BoardCanInit();
        CanServiceInit();
    }
}

bool CanServiceReceiveCommand(CanCommandFrame_t *cmd)
{
    CAN_RxMessage_T rxMsg;
    uint8_t targetId;
    uint8_t budget;

    if (cmd == NULL)
    {
        return false;
    }

    cmd->valid = false;

    /* Drain the FIFO until a command addressed to this node turns up (or the
     * FIFO is empty). Enum frames are handled inline and frames that are not
     * for us are skipped — they must NOT abort the drain: the hardware FIFO is
     * only 3 messages deep, and a back-to-back master burst (e.g. POLL +
     * ESTOP + CONFIG-CALIBRATE on a BOOT long-press) overflows it when each
     * unrelated frame ends the read loop for a whole 10 ms control tick. The
     * budget bounds the worst-case work per call. */
    for (budget = 8U; budget > 0U; budget--)
    {
        if (s_hasPendingRx != 0U)
        {
            rxMsg = s_pendingRx;
            s_hasPendingRx = 0U;
        }
        else
        {
            if (CAN_ReadStatusFlag(CAN1, CAN_FLAG_F0MP) == RESET)
            {
                return false;
            }
            CAN_RxMessage(CAN1, CAN_RX_FIFO_0, &rxMsg);
            CAN_ReleaseFIFO(CAN1, CAN_RX_FIFO_0);
        }

        /* A directly-read frame may be a master enumeration frame (buffered
         * frames are never these — CanServicePoll() already handled those). */
        if (CanServiceHandleEnum(&rxMsg))
        {
            continue;
        }

        if ((rxMsg.typeID != CAN_TYPEID_STD) || (rxMsg.stdID != MASTER_CAN_ID) ||
            (rxMsg.dataLengthCode < 2U))
        {
            continue;
        }

        targetId = rxMsg.data[1];
        if ((targetId != NodeIdGet()) && (targetId != BROADCAST_ID))
        {
            continue;
        }

        break;
    }
    if (budget == 0U)
    {
        return false;
    }

    cmd->target_id = targetId;
    cmd->base_mode = rxMsg.data[0] & 0x03U;
    cmd->sub_mode = (rxMsg.data[0] >> 2) & 0x07U;
    cmd->target_angle = 0.0f;
    cmd->value = 0;
    cmd->config_pwm = 0U;
    cmd->config_ext_cmd = 0U;
    cmd->config_timeout_s = 0U;
    cmd->config_report_s = 0U;
    cmd->valid = true;

    if (cmd->base_mode == CAN_CMD_CONTROL)
    {
        uint16_t posRaw;

        if (rxMsg.dataLengthCode < 6U)
        {
            cmd->valid = false;
            return false;
        }

        posRaw = (uint16_t)(((uint16_t)rxMsg.data[2] << 8) | rxMsg.data[3]);
        cmd->target_angle = ANGLE_CALIB_MIN_DEG +
                            ((float)posRaw / 65535.0f) *
                            (ANGLE_CALIB_MAX_DEG - ANGLE_CALIB_MIN_DEG);
        cmd->value = (int16_t)(((uint16_t)rxMsg.data[4] << 8) | rxMsg.data[5]);
    }
    else if (cmd->base_mode == CAN_CMD_CONFIG)
    {
        if (rxMsg.dataLengthCode < 8U)
        {
            cmd->valid = false;
            return false;
        }

        cmd->config_pwm = (uint16_t)(((uint16_t)rxMsg.data[2] << 8) | rxMsg.data[3]);
        cmd->config_ext_cmd = rxMsg.data[4];
        cmd->config_timeout_s = rxMsg.data[6];
        cmd->config_report_s = rxMsg.data[7];
    }

    s_subMode = cmd->sub_mode;
    return true;
}

void CanServiceSendFeedback(const motor_ctrl_t *ctrl, uint8_t baseMode, uint8_t statusCode)
{
    uint8_t payload[8] = {0};
    float angle = motor_ctrl_get_angle();
    uint16_t posRaw;
    int16_t actualPwm = 0;

    /* An unprovisioned node has no id yet — stay off the feedback ids until the
     * master has assigned one (otherwise we would transmit on id 0). */
    if (NodeIdGet() == NODE_ID_UNSET)
    {
        return;
    }

    if (ctrl != NULL)
    {
        actualPwm = ctrl->actual_pwm;
        s_subMode = ctrl->sub_mode;
    }

    if (angle < ANGLE_CALIB_MIN_DEG)
    {
        angle = ANGLE_CALIB_MIN_DEG;
    }
    if (angle > ANGLE_CALIB_MAX_DEG)
    {
        angle = ANGLE_CALIB_MAX_DEG;
    }

    posRaw = (uint16_t)(((angle - ANGLE_CALIB_MIN_DEG) /
                         (ANGLE_CALIB_MAX_DEG - ANGLE_CALIB_MIN_DEG)) * 65535.0f);

    payload[0] = (uint8_t)((statusCode << 5) | ((s_subMode & 0x03U) << 2) | (baseMode & 0x03U));
    payload[1] = 0U;
    payload[2] = (uint8_t)(posRaw >> 8);
    payload[3] = (uint8_t)posRaw;
    payload[4] = (uint8_t)((uint16_t)actualPwm >> 8);
    payload[5] = (uint8_t)actualPwm;
    payload[6] = 0U;
    payload[7] = 0U;

    CanSendFrame((uint32_t)NodeIdGet(), payload, 8U);
}

void CanServiceSendCalibrationLimit(uint8_t direction, float angleDeg, uint16_t rawCount)
{
    uint8_t payload[8] = {0};

    payload[0] = CAN_EVENT_CMD_CALIBRATION_LIMIT;
    payload[1] = direction;
    CanPackAngleX100(angleDeg, &payload[2]);
    payload[6] = (uint8_t)(rawCount & 0xFFU);
    payload[7] = (uint8_t)(rawCount >> 8);

    CanSendFrame(CAN_STD_ID_EVENT_BASE + (uint32_t)NodeIdGet(), payload, 8U);
}

void CanServiceSendCalibrationResult(uint8_t ok, float reverseRaw, float forwardRaw, float rawSpan)
{
    uint8_t payload[8] = {0};

    payload[0] = CAN_EVENT_CMD_CALIBRATION_RESULT;
    payload[1] = ok ? 1U : 0U;
    if (ok != 0U)
    {
        CanPackU16X100(reverseRaw, &payload[2]);
        CanPackU16X100(forwardRaw, &payload[4]);
        CanPackU16X100(rawSpan, &payload[6]);
    }

    CanSendFrame(CAN_STD_ID_EVENT_BASE + (uint32_t)NodeIdGet(), payload, 8U);
}

void CanServiceSendAppVersion(void)
{
    uint8_t payload[8] = {0};

    if (NodeIdGet() == NODE_ID_UNSET)
    {
        return;
    }

    payload[0] = CAN_EVENT_CMD_APP_VERSION;
    payload[1] = (uint8_t)APM32_APP_VERSION_MAJOR;
    payload[2] = (uint8_t)APM32_APP_VERSION_MINOR;
    payload[3] = (uint8_t)APM32_APP_VERSION_PATCH;
#ifdef WITH_BOOTLOADER
    payload[4] = 1U;
#endif
#ifdef TEST_BUILD
    payload[5] = 1U;
#endif

    CanSendFrame(CAN_STD_ID_EVENT_BASE + (uint32_t)NodeIdGet(), payload, 8U);
}

void CanServicePoll(void)
{
    /* Emit a due ENUM_ACK (uid-backoff after a POLL/OFFER/ASSIGN). */
    CanServiceServiceAck();
    CanServiceRawDebugPoll();

    if ((s_hasPendingRx == 0U) && (CAN_ReadStatusFlag(CAN1, CAN_FLAG_F0MP) != RESET))
    {
        CAN_RxMessage_T rx;
        CAN_RxMessage(CAN1, CAN_RX_FIFO_0, &rx);
        CAN_ReleaseFIFO(CAN1, CAN_RX_FIFO_0);

        /* Handle master enumeration frames inline; buffer everything else. */
        if (!CanServiceHandleEnum(&rx))
        {
            s_pendingRx = rx;
            s_hasPendingRx = 1U;
        }
    }
}
