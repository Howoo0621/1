#include "can_service.h"
#include "app_config.h"
#include "board_driver.h"
#include "angle_sensor.h"
#include "adc_service.h"
#include "system_state.h"
#include "system_tick.h"
#include "control_protection.h"
#include "node_id.h"
#include "apm32f10x_can.h"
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

static void CanSendFrame(uint32_t stdId, const uint8_t *data, uint8_t len)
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

    (void)CAN_TxMessage(CAN1, &txMsg);
}

/* ---- Master-driven enumeration (slave side) ------------------------------
 * The slave is passive: the ESP32 master assigns the id. We answer roll-calls
 * and id offers with ENUM_ACK(id, uid), after a small uid-derived backoff so
 * concurrent answers from several boards do not collide on the bus. */

static uint8_t  s_ackPending = 0U;   /* an ENUM_ACK is scheduled               */
static uint8_t  s_ackId      = 0U;   /* id to report in the pending ACK        */
static uint32_t s_ackDueMs   = 0U;   /* when the pending ACK is due            */
static uint32_t s_ackSeq     = 0U;   /* per-schedule counter, varies the backoff */

/* ---- Boot-time tick counter for physical-position enumeration ----
 * s_tickStart:   captured once near the start of app boot.
 * s_tickLatched: boot age (now - s_tickStart) re-latched on EVERY ENUM_POLL.
 *                POLL is a broadcast, so all nodes latch at the same instant
 *                and the latched ages of one poll cycle compare exactly:
 *                larger = powered earlier. Re-latching every cycle (instead of
 *                freezing on the first POLL) keeps ages from different cycles
 *                anchored to a poll the master knows the send time of, so a
 *                node that boots late or loses one POLL to a full RX FIFO is
 *                never compared against ages latched at a different poll —
 *                that mismatch used to inflate its age by whole poll periods
 *                and push it to the front of the id order.
 *                0 = never latched (no POLL heard yet). */
static uint32_t s_tickStart   = 0U;
static uint32_t s_tickLatched = 0U;
static uint8_t  s_tickStarted = 0U;

void CanServiceBootTickStart(void)
{
    if (s_tickStarted == 0U)
    {
        s_tickStart   = SystemTickGetMs();
        s_tickStarted = 1U;
    }
}

/* Send ENUM_ACK: [0]=id, [1..4]=uid LE32, [5..7]=boot age LE24 (ms, latched
 * at the most recent ENUM_POLL; 0 = no POLL heard yet). */
static void CanServiceSendEnumAck(uint8_t id, uint32_t uid)
{
    uint8_t d[8];
    d[0] = id;
    d[1] = (uint8_t)(uid & 0xFFU);
    d[2] = (uint8_t)((uid >> 8) & 0xFFU);
    d[3] = (uint8_t)((uid >> 16) & 0xFFU);
    d[4] = (uint8_t)((uid >> 24) & 0xFFU);
    d[5] = (uint8_t)(s_tickLatched & 0xFFU);
    d[6] = (uint8_t)((s_tickLatched >> 8) & 0xFFU);
    d[7] = (uint8_t)((s_tickLatched >> 16) & 0xFFU);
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

    /* Roll-call: a provisioned node answers with its id + uid.
     * The broadcast POLL also latches the boot age on every node
     * simultaneously, so the latched ages of one cycle reflect power-on
     * order: larger = powered earlier. */
    if (rx->stdID == CAN_STD_ID_ENUM_POLL)
    {
        if (s_tickStarted != 0U)
        {
            s_tickLatched = (SystemTickGetMs() - s_tickStart) & 0xFFFFFFU;
            if (s_tickLatched == 0U)
            {
                s_tickLatched = 1U;   /* 0 is reserved for "no POLL heard" */
            }
        }
        uint8_t myId = NodeIdGet();
        if ((myId >= NODE_ID_MIN) && (myId <= NODE_ID_MAX))
        {
            CanServiceScheduleAck(myId);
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
        /* An unprovisioned node (id still NODE_ID_UNSET) must ignore all motor
         * and config commands until the master assigns it an id. Because
         * BROADCAST_ID == NODE_ID_UNSET == 0, a broadcast frame would otherwise
         * satisfy the acceptance test below and be executed before enumeration
         * (e.g. a broadcast CONTROL or CALIBRATE would drive/sweep an unassigned
         * motor). The enum frames this node does need were already handled above
         * by CanServiceHandleEnum(). */
        if (NodeIdGet() == NODE_ID_UNSET)
        {
            continue;
        }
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

        /* posRaw 0..65535 spans the CALIBRATED travel, so full-scale commands
         * always mean full physical travel regardless of this unit's span. */
        posRaw = (uint16_t)(((uint16_t)rxMsg.data[2] << 8) | rxMsg.data[3]);
        cmd->target_angle = AngleSensorCalibMinDeg() +
                            ((float)posRaw / 65535.0f) *
                            (AngleSensorCalibMaxDeg() - AngleSensorCalibMinDeg());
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

    if (angle < AngleSensorCalibMinDeg())
    {
        angle = AngleSensorCalibMinDeg();
    }
    if (angle > AngleSensorCalibMaxDeg())
    {
        angle = AngleSensorCalibMaxDeg();
    }

    posRaw = (uint16_t)(((angle - AngleSensorCalibMinDeg()) /
                         (AngleSensorCalibMaxDeg() - AngleSensorCalibMinDeg())) * 65535.0f);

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

void CanServicePoll(void)
{
    /* Emit a due ENUM_ACK (uid-backoff after a POLL/OFFER/ASSIGN). */
    CanServiceServiceAck();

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
