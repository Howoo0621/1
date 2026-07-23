#include "motor_controller.h"
#include "app_config.h"
#include "board_driver.h"
#include "sensor_mt6701.h"
#include "sensor_error.h"
#include <math.h>

void motor_ctrl_set_speed(motor_ctrl_t *ctrl, int speed);

static uint8_t s_encoder_last_ok = 0U;

static bool motor_ctrl_angle_is_valid(float angle)
{
    return SensorErrorAngleIsValid(s_encoder_last_ok, angle);
}

static float clamp_operating_angle(float angle)
{
    if (angle < ANGLE_CMD_MIN)
    {
        return ANGLE_CMD_MIN;
    }
    if (angle > ANGLE_CMD_MAX)
    {
        return ANGLE_CMD_MAX;
    }
    return angle;
}

static void motor_ctrl_enter_fault(motor_ctrl_t *ctrl, float safe_angle, uint8_t reason)
{
    motor_ctrl_set_speed(ctrl, 0);
    ctrl->status_code = MOTOR_STATUS_ERROR;
    ctrl->target_angle = safe_angle;
    ctrl->ideal_angle = safe_angle;
    ctrl->p_term = 0.0f;
    ctrl->d_term = 0.0f;
    ctrl->unclamped_pwm = 0.0f;
    ctrl->is_correction = false;
    ctrl->stall_counter = 0U;
    ctrl->stall_anchor_angle = safe_angle;
    ctrl->fault_latched = true;
    ctrl->fault_reason = reason;
}

void motor_ctrl_init(motor_ctrl_t *ctrl)
{
    ctrl->kp = PD_KP_DEFAULT;
    ctrl->kd = PD_KD_DEFAULT;
    ctrl->previous_error = 0.0f;
    ctrl->sub_mode = SUB_MODE_POSITION;
    ctrl->status_code = MOTOR_STATUS_IDLE;
    ctrl->target_angle = 0.0f;
    ctrl->ideal_angle = 0.0f;
    ctrl->p_term = 0.0f;
    ctrl->d_term = 0.0f;
    ctrl->unclamped_pwm = 0.0f;
    ctrl->set_speed = 0;
    ctrl->actual_pwm = 0;
    ctrl->stall_counter = 0U;
    ctrl->stall_anchor_angle = 0.0f;
    ctrl->timeout_counter = 0U;
    ctrl->min_pwm = DEFAULT_MIN_PWM;
    ctrl->timeout_ms = DEFAULT_TIMEOUT_MS;
    ctrl->last_angle = 0.0f;
    ctrl->is_correction = false;
    ctrl->fault_latched = false;
    ctrl->fault_reason = MOTOR_FAULT_NONE;
    ctrl->start_angle = 0.0f;
    ctrl->expected_time_ms = 0U;
    ctrl->elapsed_time_ms = 0U;
    ctrl->report_ms = DEFAULT_REPORT_MS;
}

float motor_ctrl_get_angle(void)
{
    float angle = 0.0f;

    s_encoder_last_ok = (Mt6701ReadAngleDeg(&angle) != 0U) ? 1U : 0U;
    if (s_encoder_last_ok == 0U)
    {
        return 0.0f;
    }

    if (angle < ANGLE_CALIB_MIN_DEG)
    {
        angle = ANGLE_CALIB_MIN_DEG;
    }
#ifdef MT6701
    if (angle > ANGLE_CALIB_MAX_DEG)
    {
        angle = ANGLE_CALIB_MAX_DEG;
    }
#endif

    return angle;
}

void motor_ctrl_set_speed(motor_ctrl_t *ctrl, int speed)
{
    const int speed_limit = (int)PWM_SPEED_LIMIT;

    if (speed > speed_limit)
    {
        speed = speed_limit;
    }
    if (speed < -speed_limit)
    {
        speed = -speed_limit;
    }

    ctrl->actual_pwm = (int16_t)speed;
    BoardSetMotorSignedPwm((int16_t)speed);
}

void motor_ctrl_set_target(motor_ctrl_t *ctrl, uint8_t sub_mode,
                           float angle_deg, int16_t speed_or_time)
{
    float current_angle = motor_ctrl_get_angle();
    int16_t speed_limit = speed_or_time;

    if (!motor_ctrl_angle_is_valid(current_angle))
    {
        motor_ctrl_enter_fault(ctrl, ctrl->last_angle, MOTOR_FAULT_SENSOR);
        return;
    }

    if (speed_limit < 0)
    {
        speed_limit = (int16_t)-speed_limit;
    }
    if (speed_limit == 0)
    {
        speed_limit = (int16_t)PWM_SPEED_LIMIT;
    }

    ctrl->sub_mode = sub_mode;
    ctrl->target_angle = clamp_operating_angle(angle_deg);
    ctrl->previous_error = 0.0f;
    motor_ctrl_set_speed(ctrl, 0);
    ctrl->stall_counter = 0U;
    ctrl->stall_anchor_angle = current_angle;
    ctrl->timeout_counter = 0U;
    ctrl->fault_latched = false;
    ctrl->fault_reason = MOTOR_FAULT_NONE;
    ctrl->last_angle = current_angle;
    ctrl->ideal_angle = ctrl->target_angle;
    ctrl->p_term = 0.0f;
    ctrl->d_term = 0.0f;
    ctrl->unclamped_pwm = 0.0f;
    ctrl->is_correction = false;

    if (sub_mode == SUB_MODE_SPEED)
    {
        ctrl->status_code = MOTOR_STATUS_RUNNING;
        ctrl->set_speed = speed_or_time;
        motor_ctrl_set_speed(ctrl, speed_or_time);
    }
    else if (sub_mode == SUB_MODE_POSITION)
    {
        /* Position control may use the full hardware duty cycle when load
         * demands it. CAN value remains meaningful for the other sub-modes. */
        ctrl->set_speed = (int16_t)PWM_SPEED_LIMIT;
        if (fabsf(ctrl->target_angle - current_angle) <= POSITION_ARRIVE_DEADBAND)
        {
            ctrl->status_code = MOTOR_STATUS_ARRIVED;
            ctrl->ideal_angle = ctrl->target_angle;
        }
        else
        {
            ctrl->status_code = MOTOR_STATUS_RUNNING;
        }
    }
    else if (sub_mode == SUB_MODE_TIMED)
    {
        ctrl->status_code = MOTOR_STATUS_RUNNING;
        ctrl->start_angle = current_angle;
        ctrl->expected_time_ms = (uint16_t)speed_or_time;
        ctrl->elapsed_time_ms = 0U;
        ctrl->set_speed = (int16_t)PWM_SPEED_LIMIT;
    }
    else
    {
        ctrl->status_code = MOTOR_STATUS_ERROR;
        ctrl->fault_latched = true;
        ctrl->fault_reason = MOTOR_FAULT_SENSOR;
    }
}

void motor_ctrl_emergency_stop(motor_ctrl_t *ctrl)
{
    motor_ctrl_set_speed(ctrl, 0);
    ctrl->sub_mode = SUB_MODE_SPEED;
    ctrl->set_speed = 0;
    ctrl->status_code = MOTOR_STATUS_IDLE;
    ctrl->fault_latched = false;
    ctrl->fault_reason = MOTOR_FAULT_NONE;
    ctrl->is_correction = false;
    ctrl->p_term = 0.0f;
    ctrl->d_term = 0.0f;
    ctrl->unclamped_pwm = 0.0f;
}

void motor_ctrl_force_fault(motor_ctrl_t *ctrl, uint8_t reason)
{
    motor_ctrl_enter_fault(ctrl, ctrl->last_angle, reason);
}

bool motor_ctrl_update(motor_ctrl_t *ctrl, float now_angle)
{
    float error;
    float derivative;
    float pos_err;
    bool state_changed = false;

    if (ctrl->fault_latched)
    {
        motor_ctrl_set_speed(ctrl, 0);
        return false;
    }
    if ((ctrl->status_code != MOTOR_STATUS_ARRIVED) &&
        (ctrl->status_code != MOTOR_STATUS_RUNNING))
    {
        return false;
    }
    if (ctrl->sub_mode == SUB_MODE_SPEED)
    {
        return false;
    }
    if (!motor_ctrl_angle_is_valid(now_angle))
    {
        motor_ctrl_enter_fault(ctrl, ctrl->last_angle, MOTOR_FAULT_SENSOR);
        return true;
    }

    if (ctrl->status_code == MOTOR_STATUS_ARRIVED)
    {
        float arrived_error = ctrl->target_angle - now_angle;

        if (fabsf(arrived_error) < POSITION_REENGAGE_DEADBAND)
        {
            return false;
        }

        /* The load moved the shaft outside the arrival hysteresis. Re-enter
         * closed loop using the gentle correction ramp, not normal start PWM. */
        ctrl->status_code = MOTOR_STATUS_RUNNING;
        ctrl->previous_error = arrived_error;
        ctrl->stall_counter = 0U;
        ctrl->stall_anchor_angle = now_angle;
        ctrl->timeout_counter = 0U;
        ctrl->is_correction = true;
    }
    ctrl->timeout_counter += CONTROL_LOOP_MS;

    error = ctrl->target_angle - now_angle;
    derivative = error - ctrl->previous_error;
    pos_err = error;

    /* Net-progress stall bookkeeping (replaces a per-cycle speed gate). While
     * clearly off-target and past the startup ramp, the shaft must make at least
     * STALL_PROGRESS_DEG of headway within STALL_DETECT_CYCLES; each time it does
     * we re-anchor and clear the count. A move that keeps advancing — even slowly,
     * e.g. breaking static friction off a calibration end stop near 0 deg — never
     * trips; only a shaft truly frozen against a jam runs the count out and latches
     * MOTOR_FAULT_STALL below. The old gate (angle_change < STALL_SPEED_THRESH)
     * mis-fired on legitimately slow moves, reporting a false stall in-range. */
    if (fabsf(pos_err) > POSITION_TOLERANCE)
    {
        float target_direction = (ctrl->target_angle >= ctrl->stall_anchor_angle) ? 1.0f : -1.0f;
        float directed_progress = (now_angle - ctrl->stall_anchor_angle) * target_direction;

        if (directed_progress >= STALL_PROGRESS_DEG)
        {
            ctrl->stall_anchor_angle = now_angle;
            ctrl->stall_counter = 0U;
        }
        else
        {
            ctrl->stall_counter++;
        }
    }
    else
    {
        ctrl->stall_counter = 0U;
        ctrl->stall_anchor_angle = now_angle;
    }

    if (fabsf(pos_err) <= POSITION_ARRIVE_DEADBAND)
    {
        motor_ctrl_set_speed(ctrl, 0);
        ctrl->status_code = MOTOR_STATUS_ARRIVED;
        ctrl->stall_counter = 0U;
        ctrl->p_term = 0.0f;
        ctrl->d_term = 0.0f;
        ctrl->unclamped_pwm = 0.0f;
        ctrl->is_correction = false;
        state_changed = true;
    }
    else if (ctrl->stall_counter > STALL_DETECT_CYCLES)
    {
        /* No net headway for the whole window while off-target — a real jam. */
        motor_ctrl_enter_fault(ctrl, now_angle, MOTOR_FAULT_STALL);
        state_changed = true;
    }
    else if (ctrl->timeout_counter > (uint32_t)ctrl->timeout_ms)
    {
        motor_ctrl_enter_fault(ctrl, now_angle, MOTOR_FAULT_TIMEOUT);
        state_changed = true;
    }
    else
    {
        float output;
        int desired_pwm;
        int current_pwm = ctrl->actual_pwm;

        /* If the shaft crossed the target between samples, remove the old
         * direction immediately. The next cycle starts a gentle reverse
         * correction instead of slewing through zero while still pushing the
         * overshoot farther. */
        if ((ctrl->previous_error * error) < 0.0f)
        {
            motor_ctrl_set_speed(ctrl, 0);
            ctrl->previous_error = error;
            ctrl->last_angle = now_angle;
            ctrl->is_correction = true;
            return state_changed;
        }

        ctrl->p_term = ctrl->kp * error;
        ctrl->d_term = ctrl->kd * derivative;
        ctrl->unclamped_pwm = ctrl->p_term + ctrl->d_term;
        output = ctrl->unclamped_pwm;

        /* The motor carries load throughout the move. Keep enough duty to
         * hold that load until arrival, while allowing PD demand to rise all
         * the way to 100% instead of using a fixed kick pulse. */
        if (ctrl->is_correction)
        {
            if ((output * pos_err) <= 0.0f ||
                fabsf(output) < (float)POSITION_CORRECTION_START_PWM)
            {
                output = (pos_err > 0.0f)
                             ? (float)POSITION_CORRECTION_START_PWM
                             : -(float)POSITION_CORRECTION_START_PWM;
            }
        }
        else if ((output * pos_err) <= 0.0f ||
                 fabsf(output) < (float)ctrl->min_pwm)
        {
            output = (pos_err > 0.0f) ? (float)ctrl->min_pwm : -(float)ctrl->min_pwm;
        }

        if (output > (float)ctrl->set_speed)
        {
            output = (float)ctrl->set_speed;
        }
        if (output < -(float)ctrl->set_speed)
        {
            output = -(float)ctrl->set_speed;
        }

        desired_pwm = (int)output;

        /* Start at the load-bearing duty, then ramp upward according to PD
         * demand. This removes the kick without jumping straight to 100%. */
        if (current_pwm == 0)
        {
            int start_pwm = ctrl->is_correction
                                ? POSITION_CORRECTION_START_PWM
                                : ctrl->min_pwm;
            current_pwm = (desired_pwm > 0) ? start_pwm : -start_pwm;
        }
        else if (desired_pwm > current_pwm + POSITION_PWM_RAMP_STEP)
        {
            current_pwm += POSITION_PWM_RAMP_STEP;
        }
        else if (desired_pwm < current_pwm - POSITION_PWM_RAMP_STEP)
        {
            current_pwm -= POSITION_PWM_RAMP_STEP;
        }
        else
        {
            current_pwm = desired_pwm;
        }

        motor_ctrl_set_speed(ctrl, current_pwm);
    }

    ctrl->previous_error = error;
    ctrl->last_angle = now_angle;
    return state_changed;
}
