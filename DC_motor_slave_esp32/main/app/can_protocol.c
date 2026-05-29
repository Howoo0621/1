/**
 * @file can_protocol.c
 * @brief CAN 协议解析与反馈帧生成模块实现
 *
 * 实现 CAN 通信协议的帧解析和反馈数据组装。
 * 通过 HAL CAN 接口进行底层收发，不依赖具体硬件 SDK。
 */

#include "app/can_protocol.h"
#include "hal/hal_encoder.h"
#include "app/app_config.h"
#include "hal/hal_can.h"
#include "app/motor_controller.h"
#include "esp_log.h"
#include "hal/hal_os.h"

static const char *TAG = "CAN_PROTO";

void can_proto_check_bus_health(void)
{
    static uint32_t recovery_start_ms = 0;
    static bool recovering = false;
    
    hal_can_state_t state = hal_can_get_state();

    if (state == HAL_CAN_STATE_BUS_OFF) {
        if (!recovering) {
            hal_can_recover();
            recovery_start_ms = hal_os_get_tick_ms();
            recovering = true;
        }
    } else if (state == HAL_CAN_STATE_STOPPED) {
        if (recovering && (hal_os_get_tick_ms() - recovery_start_ms) >= 50) {
            hal_can_start();
            recovering = false;
        } else if (!recovering) {
            hal_can_start();
        }
    } else if (state == HAL_CAN_STATE_RUNNING) {
        recovering = false;
        
        uint8_t tec, rec;
        if (hal_can_get_error_counters(&tec, &rec) == 0) {
            if (tec > 96 || rec > 96) {
                ESP_LOGW(TAG, "CAN error warning: TEC=%d, REC=%d", tec, rec);
            }
        }
    }
}

bool can_proto_receive_cmd(can_cmd_t *cmd)
{
    cmd->valid = false;

    hal_can_msg_t rx_msg;
    if (hal_can_receive(&rx_msg) != 0) {
        return false;
    }

    if (rx_msg.dlc < 2) {
        return false;
    }

    if (rx_msg.id != MASTER_CAN_ID) {
        return false;
    }

    uint8_t target_id = rx_msg.data[1];
    if (target_id != MY_MOTOR_ID && target_id != BROADCAST_ID) {
        return false;
    }

    cmd->target_id  = target_id;
    cmd->base_mode  = rx_msg.data[0] & 0x03;
    cmd->sub_mode   = (rx_msg.data[0] >> 2) & 0x07;
    cmd->valid      = true;

    if (cmd->base_mode == CAN_CMD_CONTROL) {
        if (rx_msg.dlc < 6) {
            cmd->valid = false;
            return false;
        }
        uint16_t pos_raw = ((uint16_t)rx_msg.data[2] << 8) | rx_msg.data[3];
        cmd->target_angle = ANGLE_CALIB_MIN_DEG +
                            ((float)pos_raw / 65535.0f) * (ANGLE_CALIB_MAX_DEG - ANGLE_CALIB_MIN_DEG);
        cmd->value = (int16_t)(((uint16_t)rx_msg.data[4] << 8) | rx_msg.data[5]);
    } else if (cmd->base_mode == CAN_CMD_CONFIG) {
        if (rx_msg.dlc < 8) {
            cmd->valid = false;
            return false;
        }
        cmd->config_pwm = ((uint16_t)rx_msg.data[2] << 8) | rx_msg.data[3];
        cmd->config_ext_cmd = rx_msg.data[4];
        cmd->config_timeout_s = rx_msg.data[6];
        cmd->config_report_s  = rx_msg.data[7];
    }

    return true;
}

void can_proto_send_feedback(const motor_ctrl_t *ctrl,
                             uint8_t base_mode, uint8_t status_code)
{
    float current_angle = motor_ctrl_get_angle();

    hal_can_msg_t tx_msg;
    tx_msg.id          = MY_MOTOR_ID;
    tx_msg.dlc         = 8;
    tx_msg.is_extended = false;
    tx_msg.is_rtr      = false;

    tx_msg.data[0] = (status_code << 5) |
                     ((ctrl->sub_mode & 0x03) << 2) |
                     (base_mode & 0x03);

    tx_msg.data[1] = 0;

    uint16_t pos_raw = (uint16_t)(((current_angle - ANGLE_CALIB_MIN_DEG) /
                                    (ANGLE_CALIB_MAX_DEG - ANGLE_CALIB_MIN_DEG)) * 65535.0f);
    tx_msg.data[2] = (pos_raw >> 8) & 0xFF;
    tx_msg.data[3] = pos_raw & 0xFF;

    tx_msg.data[4] = (ctrl->actual_pwm >> 8) & 0xFF;
    tx_msg.data[5] = ctrl->actual_pwm & 0xFF;

    tx_msg.data[6] = 0;
    tx_msg.data[7] = 0;

    hal_can_transmit(&tx_msg, 10);
}

static void pack_angle_x100(float angle, uint8_t *out)
{
    int32_t value = (int32_t)lroundf(angle * 100.0f);
    out[0] = (uint8_t)(value & 0xFF);
    out[1] = (uint8_t)((value >> 8) & 0xFF);
    out[2] = (uint8_t)((value >> 16) & 0xFF);
    out[3] = (uint8_t)((value >> 24) & 0xFF);
}

static void pack_u16_x100(float angle, uint8_t *out)
{
    float clamped = angle;
    if (clamped < 0.0f) {
        clamped = 0.0f;
    }
    if (clamped > 360.0f) {
        clamped = 360.0f;
    }
    uint16_t value = (uint16_t)lroundf(clamped * 100.0f);
    out[0] = (uint8_t)(value & 0xFF);
    out[1] = (uint8_t)((value >> 8) & 0xFF);
}

void can_proto_send_calibration_limit(uint8_t direction, float raw_angle)
{
    hal_can_msg_t tx_msg;
    tx_msg.id          = 0x100 + MY_MOTOR_ID;
    tx_msg.dlc         = 8;
    tx_msg.is_extended = false;
    tx_msg.is_rtr      = false;

    tx_msg.data[0] = CAN_EVENT_CMD_CALIBRATION_LIMIT;
    tx_msg.data[1] = direction;
    pack_angle_x100(raw_angle, &tx_msg.data[2]);
    uint16_t raw_count = hal_encoder_get_last_raw_count();
    tx_msg.data[6] = (uint8_t)(raw_count & 0xFF);
    tx_msg.data[7] = (uint8_t)((raw_count >> 8) & 0xFF);

    hal_can_transmit(&tx_msg, 20);
}

void can_proto_send_calibration_result(bool ok,
                                       float reverse_raw,
                                       float forward_raw,
                                       float raw_span)
{
    hal_can_msg_t tx_msg;
    tx_msg.id          = 0x100 + MY_MOTOR_ID;
    tx_msg.dlc         = 8;
    tx_msg.is_extended = false;
    tx_msg.is_rtr      = false;

    tx_msg.data[0] = CAN_EVENT_CMD_CALIBRATION_RESULT;
    tx_msg.data[1] = ok ? 1 : 0;
    if (ok) {
        pack_u16_x100(reverse_raw, &tx_msg.data[2]);
        pack_u16_x100(forward_raw, &tx_msg.data[4]);
        pack_u16_x100(raw_span, &tx_msg.data[6]);
    } else {
        tx_msg.data[2] = 0;
        tx_msg.data[3] = 0;
        tx_msg.data[4] = 0;
        tx_msg.data[5] = 0;
        tx_msg.data[6] = 0;
        tx_msg.data[7] = 0;
    }

    hal_can_transmit(&tx_msg, 20);
}
