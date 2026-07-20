#include "motor_controller.h"
#include "app_config.h"
#include "board_driver.h"
#include "angle_sensor.h"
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
    float min_angle = AngleSensorCalibMinDeg() + ANGLE_LIMIT_MARGIN_REV_DEG;
    float max_angle = AngleSensorCalibMaxDeg() - ANGLE_LIMIT_MARGIN_FWD_DEG;

    if (max_angle < min_angle)
    {
        max_angle = min_angle;
    }
    if (angle < min_angle)
    {
        return min_angle;
    }
    if (angle > max_angle)
    {
        return max_angle;
    }
    return angle;
}

static void motor_ctrl_enter_fault(motor_ctrl_t *ctrl, float safe_angle, uint8_t reason)
{
    motor_ctrl_set_speed(ctrl, 0);
    ctrl->status_code = MOTOR_STATUS_ERROR;
    ctrl->target_angle = safe_angle;
    ctrl->integral = 0.0f;
    ctrl->is_startup_phase = false;
    ctrl->stall_counter = 0U;
    ctrl->stall_anchor_angle = safe_angle;
    ctrl->fast_stall_counter = 0U;
    ctrl->fast_stall_anchor = safe_angle;
    ctrl->fault_latched = true;
    ctrl->fault_reason = reason;
}

void motor_ctrl_init(motor_ctrl_t *ctrl)
{
    ctrl->kp = PI_KP_DEFAULT;
    ctrl->ki = PI_KI_DEFAULT;
    ctrl->integral = 0.0f;
    ctrl->sub_mode = SUB_MODE_POSITION;
    ctrl->status_code = MOTOR_STATUS_IDLE;
    ctrl->target_angle = 0.0f;
    ctrl->set_speed = 0;
    ctrl->actual_pwm = 0;
    ctrl->stall_counter = 0U;
    ctrl->stall_anchor_angle = 0.0f;
    ctrl->fast_stall_counter = 0U;
    ctrl->fast_stall_anchor = 0.0f;
    ctrl->timeout_counter = 0U;
    ctrl->min_pwm = DEFAULT_MIN_PWM;
    ctrl->timeout_ms = DEFAULT_TIMEOUT_MS;
    ctrl->startup_counter = 0U;
    ctrl->is_startup_phase = false;
    ctrl->last_angle = 0.0f;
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

    s_encoder_last_ok = (AngleSensorReadDeg(&angle) != 0U) ? 1U : 0U;
    if (s_encoder_last_ok == 0U)
    {
        return 0.0f;
    }

    if (angle < AngleSensorCalibMinDeg())
    {
        angle = AngleSensorCalibMinDeg();
    }
    if (angle > AngleSensorCalibMaxDeg())
    {
        angle = AngleSensorCalibMaxDeg();
    }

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
    ctrl->integral = 0.0f;
    motor_ctrl_set_speed(ctrl, 0);
    ctrl->stall_counter = 0U;
    ctrl->stall_anchor_angle = current_angle;
    ctrl->fast_stall_counter = 0U;
    ctrl->fast_stall_anchor = current_angle;
    ctrl->timeout_counter = 0U;
    ctrl->fault_latched = false;
    ctrl->fault_reason = MOTOR_FAULT_NONE;
    ctrl->startup_counter = 0U;
    ctrl->last_angle = current_angle;

    if (sub_mode == SUB_MODE_SPEED)
    {
        ctrl->status_code = MOTOR_STATUS_RUNNING;
        ctrl->set_speed = speed_or_time;
        ctrl->is_startup_phase = false;
        motor_ctrl_set_speed(ctrl, speed_or_time);
    }
    else if (sub_mode == SUB_MODE_POSITION)
    {
        ctrl->set_speed = speed_limit;
        if (fabsf(ctrl->target_angle - current_angle) <= POSITION_ARRIVE_DEADBAND)
        {
            ctrl->status_code = MOTOR_STATUS_ARRIVED;
            ctrl->is_startup_phase = false;
        }
        else
        {
            ctrl->status_code = MOTOR_STATUS_RUNNING;
            ctrl->is_startup_phase = true;
        }
    }
    else if (sub_mode == SUB_MODE_TIMED)
    {
        ctrl->status_code = MOTOR_STATUS_RUNNING;
        ctrl->start_angle = current_angle;
        ctrl->expected_time_ms = (uint16_t)speed_or_time;
        ctrl->elapsed_time_ms = 0U;
        ctrl->set_speed = (int16_t)PWM_SPEED_LIMIT;
        ctrl->is_startup_phase = true;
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
    ctrl->is_startup_phase = false;
    ctrl->fault_latched = false;
    ctrl->fault_reason = MOTOR_FAULT_NONE;
    ctrl->integral = 0.0f;
}

void motor_ctrl_force_fault(motor_ctrl_t *ctrl, uint8_t reason)
{
    motor_ctrl_enter_fault(ctrl, ctrl->last_angle, reason);
}

bool motor_ctrl_update(motor_ctrl_t *ctrl, float now_angle)
{
    float error;
    float angle_change;
    bool state_changed = false;

    if (ctrl->fault_latched)
    {
        motor_ctrl_set_speed(ctrl, 0);
        return false;
    }
    if (ctrl->status_code != MOTOR_STATUS_RUNNING)
    {
        return false;
    }

    if (!motor_ctrl_angle_is_valid(now_angle))
    {
        motor_ctrl_enter_fault(ctrl, ctrl->last_angle, MOTOR_FAULT_SENSOR);
        return true;
    }

    angle_change = fabsf(now_angle - ctrl->last_angle);
    error = ctrl->target_angle - now_angle;

    /* ── Fast angle-freeze stall ─────────────────────────────────────
     * Independent of motor current; runs for ALL sub-modes (POSITION / TIMED /
     * SPEED). Suppressed only during the startup grace while the integral is
     * still building break-away torque. Covers degraded-dampener slippage. */
    if (!ctrl->is_startup_phase && (fabsf(error) > POSITION_TOLERANCE))
    {
        if (fabsf(now_angle - ctrl->fast_stall_anchor) >= FAST_STALL_PROGRESS_DEG)
        {
            ctrl->fast_stall_anchor = now_angle;
            ctrl->fast_stall_counter = 0U;
        }
        else
        {
            ctrl->fast_stall_counter++;
        }
    }
    else
    {
        ctrl->fast_stall_anchor = now_angle;
        ctrl->fast_stall_counter = 0U;
    }

    if (ctrl->fast_stall_counter > FAST_STALL_CYCLES)
    {
        motor_ctrl_enter_fault(ctrl, now_angle, MOTOR_FAULT_STALL);
        return true;
    }

    /* SPEED mode: open-loop drive; only the freeze detector above applies. */
    if (ctrl->sub_mode == SUB_MODE_SPEED)
    {
        ctrl->last_angle = now_angle;
        return false;
    }

    ctrl->timeout_counter += CONTROL_LOOP_MS;

    /* Startup grace: purely suppresses stall detection while the integral winds
     * up the initial break-away torque. It does NOT shape the PWM, so motion
     * stays continuous. Ends once the shaft clearly moves or after
     * STARTUP_PHASE_MS. */
    if (ctrl->is_startup_phase)
    {
        ctrl->startup_counter += CONTROL_LOOP_MS;
        if ((angle_change > 0.5f) || (ctrl->startup_counter >= STARTUP_PHASE_MS))
        {
            ctrl->is_startup_phase = false;
        }
    }

    /* Net-progress stall bookkeeping. While clearly off-target and past the
     * startup grace, the shaft must make at least STALL_PROGRESS_DEG of headway
     * within STALL_DETECT_CYCLES; each time it does we re-anchor and clear the
     * count. Only a shaft truly frozen against a jam runs the count out. */
    if (!ctrl->is_startup_phase && (fabsf(error) > POSITION_TOLERANCE))
    {
        if (fabsf(now_angle - ctrl->stall_anchor_angle) >= STALL_PROGRESS_DEG)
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

    if ((fabsf(error) <= POSITION_ARRIVE_DEADBAND) &&
        (angle_change < ARRIVE_SPEED_THRESH))
    {
        motor_ctrl_set_speed(ctrl, 0);
        ctrl->status_code = MOTOR_STATUS_ARRIVED;
        ctrl->stall_counter = 0U;
        ctrl->is_startup_phase = false;
        ctrl->integral = 0.0f;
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
        /* ── Smooth PI position control ──────────────────────────────────
         * output = Kp·error + Ki·∫error.
         *
         * There is no trajectory profile, no startup kick/ramp and no
         * minimum-PWM floor — those were the sources of the old two-stage,
         * flickering motion. The proportional term sets the bulk approach
         * speed; the integral winds up to counter static friction so the
         * shaft accelerates from rest and settles on target in one continuous
         * move. The integral term is clamped to ±min_pwm (the per-node
         * friction estimate) as anti-windup: at the target it just balances
         * friction, so there is no overshoot kick, and outside that it never
         * dominates the proportional term. */
        float output;
        float dt = (float)CONTROL_LOOP_MS / 1000.0f;
        float i_max = (float)ctrl->min_pwm;
        float i_term;

        ctrl->integral += error * dt;
        i_term = ctrl->ki * ctrl->integral;
        if (i_term > i_max)
        {
            i_term = i_max;
            ctrl->integral = i_max / ctrl->ki;
        }
        else if (i_term < -i_max)
        {
            i_term = -i_max;
            ctrl->integral = -i_max / ctrl->ki;
        }

        output = (ctrl->kp * error) + i_term;

        if (output > (float)ctrl->set_speed)
        {
            output = (float)ctrl->set_speed;
        }
        if (output < -(float)ctrl->set_speed)
        {
            output = -(float)ctrl->set_speed;
        }

        motor_ctrl_set_speed(ctrl, (int)output);
    }

    ctrl->last_angle = now_angle;
    return state_changed;
}
