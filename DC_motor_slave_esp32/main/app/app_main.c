/**
 * @file app_main.c
 * @brief 应用程序主入口
 *
 * 负责硬件初始化、主控制循环调度。
 * 主循环中周期性地：
 *   1. 检查 CAN 总线健康状态
 *   2. 接收并处理 CAN 指令
 *   3. 执行电机闭环控制
 *   4. 管理指示灯状态
 *   5. 定时上报反馈数据
 *   6. 检测传感器错误并上报
 */

#include <stdio.h>
#include "app/app_config.h"
#include "app/motor_controller.h"
#include "app/angle_calibration.h"
#include "app/can_protocol.h"
#include "hal/hal_pwm.h"
#include "hal/hal_encoder.h"
#include "hal/hal_can.h"
#include "hal/hal_led.h"
#include "hal/hal_os.h"
#include "esp_log.h"

static const char *TAG = "APP_MAIN";

/** @brief 电机控制器实例 */
static motor_ctrl_t s_motor;

/** @brief 传感器错误已上报标志，避免重复上报 */
static bool s_sensor_error_reported = false;

static float s_calib_reverse_raw = 0.0f;
static float s_calib_forward_raw = 0.0f;
static float s_calib_raw_span = 0.0f;
static bool  s_calib_done_valid = false;

static void on_angle_calibration_notify(angle_cal_notify_phase_t phase,
                                        float raw_forward,
                                        float raw_reverse,
                                        float raw_span)
{
    switch (phase) {
    case ANGLE_CAL_NOTIFY_FORWARD_LIMIT:
        can_proto_send_calibration_limit(0, raw_forward);
        ESP_LOGI(TAG, "Calibration forward limit raw=%.2f count=%u",
                 raw_forward, (unsigned)hal_encoder_get_last_raw_count());
        break;
    case ANGLE_CAL_NOTIFY_REVERSE_LIMIT:
        can_proto_send_calibration_limit(1, raw_reverse);
        ESP_LOGI(TAG, "Calibration reverse limit raw=%.2f count=%u",
                 raw_reverse, (unsigned)hal_encoder_get_last_raw_count());
        break;
    case ANGLE_CAL_NOTIFY_DONE:
        s_calib_forward_raw = raw_forward;
        s_calib_reverse_raw = raw_reverse;
        s_calib_raw_span = raw_span;
        s_calib_done_valid = true;
        break;
    default:
        break;
    }
}

/**
 * @brief 初始化所有硬件外设
 *
 * 依次初始化 PWM、编码器、CAN、指示灯等 HAL 模块。
 */
static void hardware_init(void)
{
    hal_pwm_init(MOTOR_PIN_A, MOTOR_PIN_B);
    hal_encoder_init();
    angle_calibration_storage_init();
    angle_calibration_set_notify(on_angle_calibration_notify);
    hal_can_init(CAN_TX_PIN, CAN_RX_PIN);
    hal_led_init(LED_STATUS_PIN);
}

/**
 * @brief 处理收到的 CAN 指令
 *
 * 根据指令类型（查询/控制/配置/急停）执行相应操作。
 *
 * @param cmd  指向解析后的 CAN 指令结构体
 */
static void process_can_command(const can_cmd_t *cmd)
{
    switch (cmd->base_mode) {
    case CAN_CMD_QUERY:
        can_proto_send_feedback(&s_motor, CAN_CMD_QUERY, s_motor.status_code);
        break;

    case CAN_CMD_ESTOP:
        motor_ctrl_emergency_stop(&s_motor);
        ESP_LOGW(TAG, "EMERGENCY STOP!");
        can_proto_send_feedback(&s_motor, CAN_CMD_ESTOP, s_motor.status_code);
        break;

    case CAN_CMD_CONTROL:
        motor_ctrl_set_target(&s_motor, cmd->sub_mode,
                              cmd->target_angle, cmd->value);
        break;

    case CAN_CMD_CONFIG:
        if (cmd->config_ext_cmd == CAN_CONFIG_CMD_CALIBRATE) {
            motor_ctrl_emergency_stop(&s_motor);
            s_calib_done_valid = false;
            bool ok = angle_calibration_run();
            motor_ctrl_emergency_stop(&s_motor);
            ESP_LOGI(TAG, "Remote calibration %s", ok ? "done" : "failed");
            if (ok && s_calib_done_valid) {
                can_proto_send_calibration_result(true,
                                                  s_calib_reverse_raw,
                                                  s_calib_forward_raw,
                                                  s_calib_raw_span);
            } else {
                can_proto_send_calibration_result(false, 0.0f, 0.0f, 0.0f);
            }
            can_proto_send_feedback(&s_motor, CAN_CMD_CONFIG,
                                    ok ? s_motor.status_code : MOTOR_STATUS_ERROR);
            break;
        }
        if (cmd->config_pwm > 0 && cmd->config_pwm <= PWM_SPEED_LIMIT) {
            s_motor.min_pwm = cmd->config_pwm;
        }
        if (cmd->config_timeout_s > 0) {
            s_motor.timeout_ms = cmd->config_timeout_s * 1000;
        }
        if (cmd->config_report_s > 0) {
            s_motor.report_ms = cmd->config_report_s * 1000;
        }
        break;

    default:
        break;
    }
}

/**
 * @brief 检查传感器错误并上报
 *
 * 当传感器连续读取失败达到阈值时，通过 CAN 上报传感器错误状态。
 */
static void check_and_report_sensor_error(void)
{
    uint8_t error_count = hal_encoder_get_error_count();

    if (error_count >= SENSOR_ERROR_THRESHOLD) {
        if (!s_sensor_error_reported) {
            ESP_LOGE(TAG, "Sensor error detected! Continuous failures: %d", error_count);
            can_proto_send_feedback(&s_motor, CAN_CMD_QUERY, MOTOR_STATUS_SENSOR_ERROR);
            s_sensor_error_reported = true;
        }
    } else if (error_count == 0 && s_sensor_error_reported) {
        ESP_LOGI(TAG, "Sensor recovered");
        s_sensor_error_reported = false;
    }
}

/**
 * @brief 应用程序主入口（ESP-IDF 入口函数）
 *
 * 启动时按电机 ID 错开延时以避免总线冲突，
 * 然后进入主控制循环。
 */
void app_main(void)
{
    hal_os_delay_ms(MY_MOTOR_ID * 10);

    hardware_init();
    motor_ctrl_init(&s_motor);
    motor_ctrl_set_speed(&s_motor, 0);

    if (!angle_calibration_load_or_run()) {
        ESP_LOGE(TAG, "Angle calibration unavailable, motor control remains stopped until remote calibration succeeds");
    }
    motor_ctrl_emergency_stop(&s_motor);

    ESP_LOGI(TAG, "CAN Motor Controller Started. Motor ID: %d", MY_MOTOR_ID);
    ESP_LOGI(TAG, "Using MT6701 magnetic encoder on I2C (SDA=%d, SCL=%d)",
             MT6701_SDA_PIN, MT6701_SCL_PIN);

    uint32_t report_timer    = 0;
    uint8_t  led_blink_timer = 0;

    while (1) {
        /* 1. CAN 总线健康检查（Bus-Off 自动恢复） */
        can_proto_check_bus_health();

        /* 2. 排空 CAN 接收队列，处理所有待处理指令 */
        can_cmd_t cmd;
        while (can_proto_receive_cmd(&cmd)) {
            /* 收到有效指令，闪烁指示灯 */
            hal_led_set_color(0, 150, 0);
            led_blink_timer = LED_BLINK_DURATION;

            process_can_command(&cmd);
        }

        /* 3. 检查传感器错误并上报 */
        check_and_report_sensor_error();

        /* 4. 获取当前角度并执行闭环控制 */
        float now_angle = motor_ctrl_get_angle();

        if (motor_ctrl_update(&s_motor, now_angle)) {
            /* 状态发生变化（到位或异常），主动上报 */
            uint8_t report_status = s_motor.status_code;
            can_proto_send_feedback(&s_motor, CAN_CMD_QUERY, report_status);
        }

        /* 5. 控制循环节拍 */
        hal_os_delay_ms(CONTROL_LOOP_MS);
        report_timer += CONTROL_LOOP_MS;

        /* 6. 指示灯熄灭倒计时 */
        if (led_blink_timer > 0) {
            led_blink_timer--;
            if (led_blink_timer == 0) {
                hal_led_off();
            }
        }

        /* 7. 定时主动上报 */
        if (report_timer >= (uint32_t)s_motor.report_ms) {
            can_proto_send_feedback(&s_motor, CAN_CMD_QUERY, s_motor.status_code);
            report_timer = 0;
        }
    }
}
