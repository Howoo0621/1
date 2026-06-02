#include "can_service.h"
#include "app_config.h"
#include "board_driver.h"
#include "sensor_mt6701.h"
#include "adc_service.h"
#include "system_state.h"
#include "system_tick.h"
#include "control_protection.h"
#include "node_id.h"
#include "apm32f10x_can.h"
#include <math.h>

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

/* If rx is an enumeration probe, reply with this node's id (once provisioned)
 * and report it as consumed so it is not treated as a motor command. */
static bool CanServiceMaybeAnswerEnumProbe(const CAN_RxMessage_T *rx)
{
    uint8_t id;

    if ((rx->typeID != CAN_TYPEID_STD) || (rx->stdID != CAN_STD_ID_ENUM_PROBE))
    {
        return false;
    }

    id = NodeIdGet();
    if ((id >= NODE_ID_MIN) && (id <= NODE_ID_MAX))
    {
        uint8_t reply[1];
        reply[0] = id;
        CanSendFrame(CAN_STD_ID_ENUM_REPLY, reply, 1U);
    }
    return true;
}

uint8_t CanServiceProbeForMaxId(uint16_t windowMs)
{
    uint8_t probe[1];
    uint8_t maxId = 0U;
    uint32_t start;
    uint32_t lastProbe;

    probe[0] = CAN_ENUM_PROBE_MARKER;
    CanSendFrame(CAN_STD_ID_ENUM_PROBE, probe, 1U);

    start = SystemTickGetMs();
    lastProbe = start;

    while ((SystemTickGetMs() - start) < (uint32_t)windowMs)
    {
        uint32_t now = SystemTickGetMs();

        /* Re-send periodically so a single dropped frame does not leave us
         * deaf to an upstream node that would otherwise have replied. */
        if ((now - lastProbe) >= NODE_ID_ENUM_PROBE_RESEND_MS)
        {
            CanSendFrame(CAN_STD_ID_ENUM_PROBE, probe, 1U);
            lastProbe = now;
        }

        if (CAN_ReadStatusFlag(CAN1, CAN_FLAG_F0MP) != RESET)
        {
            CAN_RxMessage_T rx;
            CAN_RxMessage(CAN1, CAN_RX_FIFO_0, &rx);
            CAN_ReleaseFIFO(CAN1, CAN_RX_FIFO_0);

            if ((rx.typeID == CAN_TYPEID_STD) && (rx.stdID == CAN_STD_ID_ENUM_REPLY) &&
                (rx.dataLengthCode >= 1U) && (rx.data[0] <= NODE_ID_MAX) &&
                (rx.data[0] > maxId))
            {
                maxId = rx.data[0];
            }
        }
    }

    return maxId;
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

    if (cmd == NULL)
    {
        return false;
    }

    cmd->valid = false;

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

    /* A directly-read frame may be an enumeration probe (buffered frames are
     * never probes — CanServicePoll() already answered those). */
    if (CanServiceMaybeAnswerEnumProbe(&rxMsg))
    {
        return false;
    }

    if ((rxMsg.typeID != CAN_TYPEID_STD) || (rxMsg.stdID != MASTER_CAN_ID) ||
        (rxMsg.dataLengthCode < 2U))
    {
        return false;
    }

    targetId = rxMsg.data[1];
    if ((targetId != NodeIdGet()) && (targetId != BROADCAST_ID))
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

void CanServicePoll(void)
{
    if ((s_hasPendingRx == 0U) && (CAN_ReadStatusFlag(CAN1, CAN_FLAG_F0MP) != RESET))
    {
        CAN_RxMessage_T rx;
        CAN_RxMessage(CAN1, CAN_RX_FIFO_0, &rx);
        CAN_ReleaseFIFO(CAN1, CAN_RX_FIFO_0);

        /* Answer enumeration probes inline; buffer everything else. */
        if (!CanServiceMaybeAnswerEnumProbe(&rx))
        {
            s_pendingRx = rx;
            s_hasPendingRx = 1U;
        }
    }
}
