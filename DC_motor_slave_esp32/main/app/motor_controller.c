/**
 * @file motor_controller.c
 * @brief 电机控制器模块实现
 *
 * 包含 PD 位置闭环、轻量梯形轨迹、速度前馈、堵转保护、超时保护等核心算法。
 * 通过 HAL 层接口驱动电机和读取传感器，不直接依赖任何硬件 SDK。
 */

#include "app/motor_controller.h"
#include "app/app_config.h"
#include "hal/hal_pwm.h"
#include "hal/hal_encoder.h"
#include "esp_log.h"
#include <math.h>
#include <stdbool.h>

static const char *TAG = "MOTOR_CTRL";

void motor_ctrl_set_speed(motor_ctrl_t *ctrl, int speed);

static bool motor_ctrl_angle_is_valid(float angle)
{
    return hal_encoder_last_read_ok() && isfinite(angle);
}

static void motor_ctrl_enter_fault(motor_ctrl_t *ctrl, float safe_angle, uint8_t reason)
{
    motor_ctrl_set_speed(ctrl, 0);
    ctrl->status_code      = MOTOR_STATUS_ERROR;
    ctrl->target_angle     = safe_angle;
    ctrl->ideal_angle      = safe_angle;
    ctrl->profile_angle    = safe_angle;
    ctrl->profile_velocity = 0.0f;
    ctrl->is_startup_phase = false;
    ctrl->stall_counter    = 0;
    ctrl->fault_latched    = true;
    ctrl->fault_reason     = reason;
}

static void motor_ctrl_reset_profile(motor_ctrl_t *ctrl, float current_angle)
{
    ctrl->profile_angle = current_angle;
    ctrl->profile_velocity = 0.0f;
    ctrl->ideal_angle = current_angle;
}

static void motor_ctrl_update_profile(motor_ctrl_t *ctrl)
{
    float dt = (float)CONTROL_LOOP_MS / 1000.0f;
    float remaining = ctrl->target_angle - ctrl->profile_angle;
    float direction = (remaining >= 0.0f) ? 1.0f : -1.0f;
    float speed_abs = fabsf(ctrl->profile_velocity);
    float stop_dist = (speed_abs * speed_abs) / (2.0f * TRAJ_MAX_ACCEL_DPS2);

    if (fabsf(remaining) <= POSITION_ARRIVE_DEADBAND && speed_abs <= ARRIVE_SPEED_THRESH / dt) {
        ctrl->profile_angle = ctrl->target_angle;
        ctrl->profile_velocity = 0.0f;
        ctrl->ideal_angle = ctrl->target_angle;
        return;
    }

    if (fabsf(remaining) <= stop_dist) {
        speed_abs -= TRAJ_MAX_ACCEL_DPS2 * dt;
    } else {
        speed_abs += TRAJ_MAX_ACCEL_DPS2 * dt;
    }

    if (speed_abs < 0.0f) speed_abs = 0.0f;
    if (speed_abs > TRAJ_MAX_VEL_DPS) speed_abs = TRAJ_MAX_VEL_DPS;

    ctrl->profile_velocity = direction * speed_abs;
    ctrl->profile_angle += ctrl->profile_velocity * dt;

    if ((direction > 0.0f && ctrl->profile_angle > ctrl->target_angle) ||
        (direction < 0.0f && ctrl->profile_angle < ctrl->target_angle)) {
        ctrl->profile_angle = ctrl->target_angle;
        ctrl->profile_velocity = 0.0f;
    }

    ctrl->ideal_angle = ctrl->profile_angle;
}

void motor_ctrl_init(motor_ctrl_t *ctrl)
{
    ctrl->kp             = PD_KP_DEFAULT;
    ctrl->kd             = PD_KD_DEFAULT;
    ctrl->previous_error = 0.0f;

    ctrl->sub_mode       = SUB_MODE_POSITION;
    ctrl->status_code    = MOTOR_STATUS_IDLE;
    ctrl->target_angle   = 0.0f;
    ctrl->ideal_angle    = 0.0f;
    ctrl->set_speed      = 0;
    ctrl->actual_pwm     = 0;

    ctrl->stall_counter    = 0;
    ctrl->timeout_counter  = 0;
    ctrl->min_pwm          = DEFAULT_MIN_PWM;
    ctrl->timeout_ms       = DEFAULT_TIMEOUT_MS;

    ctrl->startup_counter  = 0;
    ctrl->is_startup_phase = false;
    ctrl->last_angle       = 0.0f;
    ctrl->profile_angle    = 0.0f;
    ctrl->profile_velocity = 0.0f;
    ctrl->fault_latched    = false;
    ctrl->fault_reason     = MOTOR_FAULT_NONE;

    ctrl->start_angle      = 0.0f;
    ctrl->expected_time_ms = 0;
    ctrl->elapsed_time_ms  = 0;

    ctrl->report_ms        = DEFAULT_REPORT_MS;
}

float motor_ctrl_get_angle(void)
{
    float angle = 0.0f;
    
    if (hal_encoder_read_angle(&angle) != 0) {
        return 0.0f;
    }
    
    if (angle < ANGLE_CALIB_MIN_DEG) angle = ANGLE_CALIB_MIN_DEG;
    if (angle > ANGLE_CALIB_MAX_DEG) angle = ANGLE_CALIB_MAX_DEG;
    
    return angle;
}

void motor_ctrl_set_speed(motor_ctrl_t *ctrl, int speed)
{
    if (speed > PWM_SPEED_LIMIT)  speed = PWM_SPEED_LIMIT;
    if (speed < -PWM_SPEED_LIMIT) speed = -PWM_SPEED_LIMIT;

    ctrl->actual_pwm = (int16_t)speed;
    hal_pwm_set_speed(speed);
}

static float clamp_operating_angle(float angle)
{
    if (angle < ANGLE_CMD_MIN) {
        return ANGLE_CMD_MIN;
    }
    if (angle > ANGLE_CMD_MAX) {
        return ANGLE_CMD_MAX;
    }
    return angle;
}

void motor_ctrl_set_target(motor_ctrl_t *ctrl, uint8_t sub_mode,
                           float angle_deg, int16_t speed_or_time)
{
    float current_angle = motor_ctrl_get_angle();
    if (!motor_ctrl_angle_is_valid(current_angle)) {
        current_angle = ctrl->last_angle;
    }

    ctrl->sub_mode     = sub_mode;
    ctrl->status_code  = MOTOR_STATUS_RUNNING;
    ctrl->target_angle = clamp_operating_angle(angle_deg);

    ctrl->previous_error  = 0.0f;
    ctrl->stall_counter   = 0;
    ctrl->timeout_counter = 0;
    ctrl->fault_latched   = false;
    ctrl->fault_reason    = MOTOR_FAULT_NONE;

    ctrl->startup_counter  = 0;
    ctrl->is_startup_phase = true;
    ctrl->last_angle       = current_angle;
    motor_ctrl_reset_profile(ctrl, current_angle);

    ESP_LOGI(TAG, "New target: mode=%d, target=%.1f, current=%.1f, speed=%d",
             sub_mode, angle_deg, current_angle, speed_or_time);

    if (sub_mode == SUB_MODE_SPEED) {
        ctrl->set_speed = speed_or_time;
        ctrl->is_startup_phase = false;
        motor_ctrl_set_speed(ctrl, speed_or_time);
    } else if (sub_mode == SUB_MODE_POSITION) {
        ctrl->set_speed = speed_or_time;
    } else if (sub_mode == SUB_MODE_TIMED) {
        ctrl->start_angle      = current_angle;
        ctrl->expected_time_ms = (uint16_t)speed_or_time;
        ctrl->elapsed_time_ms  = 0;
        ctrl->set_speed        = PWM_SPEED_LIMIT;
    }
}

void motor_ctrl_emergency_stop(motor_ctrl_t *ctrl)
{
    motor_ctrl_set_speed(ctrl, 0);
    ctrl->sub_mode         = SUB_MODE_SPEED;
    ctrl->set_speed        = 0;
    ctrl->status_code      = MOTOR_STATUS_IDLE;
    ctrl->is_startup_phase = false;
    ctrl->fault_latched    = false;
    ctrl->fault_reason     = MOTOR_FAULT_NONE;
    ctrl->profile_velocity = 0.0f;
}

bool motor_ctrl_update(motor_ctrl_t *ctrl, float now_angle)
{
    if (ctrl->fault_latched) {
        motor_ctrl_set_speed(ctrl, 0);
        return false;
    }
    if (ctrl->status_code != MOTOR_STATUS_RUNNING) {
        return false;
    }
    if (ctrl->sub_mode == SUB_MODE_SPEED) {
        return false;
    }

    if (!motor_ctrl_angle_is_valid(now_angle)) {
        motor_ctrl_enter_fault(ctrl, ctrl->last_angle, MOTOR_FAULT_SENSOR);
        ESP_LOGE(TAG, "Angle sensor read failed, motor stopped");
        return true;
    }

    motor_ctrl_update_profile(ctrl);
    ctrl->timeout_counter += CONTROL_LOOP_MS;

    float error        = ctrl->ideal_angle - now_angle;
    float derivative   = error - ctrl->previous_error;
    float angle_change = fabsf(now_angle - ctrl->last_angle);
    bool state_changed = false;

    if (ctrl->is_startup_phase) {
        ctrl->startup_counter += CONTROL_LOOP_MS;

        if (angle_change > 0.5f) {
            ctrl->is_startup_phase = false;
            ESP_LOGI(TAG, "Startup successful, motor moving (delta=%.2f)", angle_change);
        } else if (ctrl->startup_counter >= STARTUP_PHASE_MS) {
            ctrl->is_startup_phase = false;
            ESP_LOGW(TAG, "Startup phase timeout, motor not moving yet");
        }
    }

    uint16_t stall_threshold = ctrl->is_startup_phase ?
                               STALL_DETECT_CYCLES_STARTUP : STALL_DETECT_CYCLES;
    float stall_speed_thresh = ctrl->is_startup_phase ?
                               STALL_SPEED_THRESH_STARTUP : STALL_SPEED_THRESH;

    float pos_err = ctrl->target_angle - now_angle;

    if (fabsf(pos_err) <= POSITION_ARRIVE_DEADBAND &&
        fabsf(derivative) < ARRIVE_SPEED_THRESH &&
        fabsf(ctrl->profile_velocity) < ARRIVE_SPEED_THRESH * 100.0f) {

        motor_ctrl_set_speed(ctrl, 0);
        ctrl->status_code      = MOTOR_STATUS_ARRIVED;
        ctrl->stall_counter    = 0;
        ctrl->is_startup_phase = false;
        ctrl->profile_velocity = 0.0f;
        state_changed = true;
        ESP_LOGI(TAG, "Target arrived: %.1f", now_angle);
    } else if (fabsf(pos_err) > POSITION_TOLERANCE &&
               fabsf(derivative) < stall_speed_thresh) {

        ctrl->stall_counter++;
        if (ctrl->stall_counter > stall_threshold) {
            uint16_t stall_count = ctrl->stall_counter;
            motor_ctrl_enter_fault(ctrl, now_angle, MOTOR_FAULT_STALL);
            state_changed = true;
            ESP_LOGE(TAG, "Motor stalled! angle=%.1f, target=%.1f, pwm=%d, stall_cnt=%d",
                     now_angle, ctrl->target_angle, ctrl->actual_pwm, stall_count);
        }
    } else if (ctrl->timeout_counter > (uint32_t)ctrl->timeout_ms) {
        motor_ctrl_enter_fault(ctrl, now_angle, MOTOR_FAULT_TIMEOUT);
        state_changed = true;
        ESP_LOGE(TAG, "Motion timeout! angle=%.1f, target=%.1f", now_angle, ctrl->target_angle);
    } else {
        ctrl->stall_counter = 0;

        float output = (ctrl->kp * error) + (ctrl->kd * derivative) +
                       (TRAJ_VEL_FF_GAIN * ctrl->profile_velocity);

        if (ctrl->is_startup_phase) {
            int startup_pwm = STARTUP_INITIAL_PWM +
                              (ctrl->startup_counter / CONTROL_LOOP_MS) * STARTUP_PWM_STEP;

            int max_startup = (int)fabsf(output);
            if (max_startup > ctrl->set_speed) max_startup = ctrl->set_speed;
            if (startup_pwm > max_startup) startup_pwm = max_startup;
            if (output < 0) startup_pwm = -startup_pwm;

            output = (float)startup_pwm;

            if (ctrl->startup_counter % 100 == 0) {
                ESP_LOGI(TAG, "Startup: pwm=%d, angle=%.1f, target=%.1f, delta=%.2f",
                         startup_pwm, now_angle, ctrl->target_angle, angle_change);
            }
        } else {
            if (output > 0 && output < ctrl->min_pwm) output = (float)ctrl->min_pwm;
            else if (output < 0 && output > -ctrl->min_pwm) output = -(float)ctrl->min_pwm;

            if (fabsf(pos_err) > POSITION_ARRIVE_DEADBAND &&
                fabsf(pos_err) <= POSITION_TOLERANCE) {
                float creep = (pos_err > 0.0f) ? (float)ctrl->min_pwm : -(float)ctrl->min_pwm;
                if (fabsf(output) < fabsf(creep) || (output * pos_err < 0.0f))
                    output = creep;
            }
        }

        if (output > ctrl->set_speed)  output = (float)ctrl->set_speed;
        if (output < -ctrl->set_speed) output = -(float)ctrl->set_speed;

        motor_ctrl_set_speed(ctrl, (int)output);
    }

    ctrl->previous_error = error;
    ctrl->last_angle = now_angle;
    return state_changed;
}
