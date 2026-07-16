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
    float min_angle = Mt6701CalibMinDeg() + ANGLE_LIMIT_MARGIN_REV_DEG;
    float max_angle = Mt6701CalibMaxDeg() - ANGLE_LIMIT_MARGIN_FWD_DEG;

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
    ctrl->ideal_angle = safe_angle;
    ctrl->profile_angle = safe_angle;
    ctrl->profile_velocity = 0.0f;
    ctrl->is_startup_phase = false;
    ctrl->stall_counter = 0U;
    ctrl->stall_anchor_angle = safe_angle;
    ctrl->fast_stall_counter = 0U;
    ctrl->fast_stall_anchor = safe_angle;
    ctrl->fault_latched = true;
    ctrl->fault_reason = reason;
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

    if ((fabsf(remaining) <= POSITION_ARRIVE_DEADBAND) &&
        (speed_abs <= ARRIVE_SPEED_THRESH / dt))
    {
        ctrl->profile_angle = ctrl->target_angle;
        ctrl->profile_velocity = 0.0f;
        ctrl->ideal_angle = ctrl->target_angle;
        return;
    }

    if (fabsf(remaining) <= stop_dist)
    {
        speed_abs -= TRAJ_MAX_ACCEL_DPS2 * dt;
    }
    else
    {
        speed_abs += TRAJ_MAX_ACCEL_DPS2 * dt;
    }

    if (speed_abs < 0.0f)
    {
        speed_abs = 0.0f;
    }
    if (speed_abs > TRAJ_MAX_VEL_DPS)
    {
        speed_abs = TRAJ_MAX_VEL_DPS;
    }

    ctrl->profile_velocity = direction * speed_abs;
    ctrl->profile_angle += ctrl->profile_velocity * dt;

    if (((direction > 0.0f) && (ctrl->profile_angle > ctrl->target_angle)) ||
        ((direction < 0.0f) && (ctrl->profile_angle < ctrl->target_angle)))
    {
        ctrl->profile_angle = ctrl->target_angle;
        ctrl->profile_velocity = 0.0f;
    }

    ctrl->ideal_angle = ctrl->profile_angle;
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
    ctrl->kick_counter = 0U;
    ctrl->is_startup_phase = false;
    ctrl->last_angle = 0.0f;
    ctrl->profile_angle = 0.0f;
    ctrl->profile_velocity = 0.0f;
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

    if (angle < Mt6701CalibMinDeg())
    {
        angle = Mt6701CalibMinDeg();
    }
    if (angle > Mt6701CalibMaxDeg())
    {
        angle = Mt6701CalibMaxDeg();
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
    ctrl->previous_error = 0.0f;
    motor_ctrl_set_speed(ctrl, 0);
    ctrl->stall_counter = 0U;
    ctrl->stall_anchor_angle = current_angle;
    ctrl->fast_stall_counter = 0U;
    ctrl->fast_stall_anchor = current_angle;
    ctrl->timeout_counter = 0U;
    ctrl->fault_latched = false;
    ctrl->fault_reason = MOTOR_FAULT_NONE;
    ctrl->startup_counter = 0U;
    ctrl->kick_counter = 0U;
    ctrl->last_angle = current_angle;
    motor_ctrl_reset_profile(ctrl, current_angle);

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
            ctrl->ideal_angle = ctrl->target_angle;
            ctrl->profile_angle = ctrl->target_angle;
            ctrl->profile_velocity = 0.0f;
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
    ctrl->profile_velocity = 0.0f;
}

void motor_ctrl_force_fault(motor_ctrl_t *ctrl, uint8_t reason)
{
    motor_ctrl_enter_fault(ctrl, ctrl->last_angle, reason);
}

bool motor_ctrl_update(motor_ctrl_t *ctrl, float now_angle)
{
    float error;
    float derivative;
    float angle_change;
    float pos_err;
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
    // if (ctrl->sub_mode == SUB_MODE_SPEED)
    // {
    //     return false;
    // }

    if (!motor_ctrl_angle_is_valid(now_angle))
    {
        motor_ctrl_enter_fault(ctrl, ctrl->last_angle, MOTOR_FAULT_SENSOR);
        return true;
    }
    /* ── Fast angle-freeze stall ─────────────────────────────────────
     * Independent of motor current; runs for ALL sub-modes (POSITION / TIMED / SPEED).
     * Only suppressed during the startup phase.
     * Covers the degraded-dampener slippage case */
    {
        /* Precompute parameters */
        angle_change = fabsf(now_angle - ctrl->last_angle);
        pos_err = ctrl->target_angle - now_angle;

        if (!ctrl->is_startup_phase && (fabsf(pos_err) > POSITION_TOLERANCE)) 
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
    }

    /* SPEED mode: fast freeze ran above. New angle update. */
    if (ctrl->sub_mode == SUB_MODE_SPEED)
    {
        ctrl->last_angle = now_angle;
        return false;
    }

    motor_ctrl_update_profile(ctrl);
    ctrl->timeout_counter += CONTROL_LOOP_MS;

    error = ctrl->ideal_angle - now_angle;
    derivative = error - ctrl->previous_error;

    if (ctrl->is_startup_phase)
    {
        ctrl->startup_counter += CONTROL_LOOP_MS;
        if ((angle_change > 0.5f) || (ctrl->startup_counter >= STARTUP_PHASE_MS))
        {
            ctrl->is_startup_phase = false;
        }
    }


    /* Net-progress stall bookkeeping (replaces a per-cycle speed gate). While
     * clearly off-target and past the startup ramp, the shaft must make at least
     * STALL_PROGRESS_DEG of headway within STALL_DETECT_CYCLES; each time it does
     * we re-anchor and clear the count. A move that keeps advancing — even slowly,
     * e.g. breaking static friction off a calibration end stop near 0 deg — never
     * trips; only a shaft truly frozen against a jam runs the count out and latches
     * MOTOR_FAULT_STALL below. The old gate (angle_change < STALL_SPEED_THRESH)
     * mis-fired on legitimately slow moves, reporting a false stall in-range. */
    if (!ctrl->is_startup_phase && (fabsf(pos_err) > POSITION_TOLERANCE))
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

    if ((fabsf(pos_err) <= POSITION_ARRIVE_DEADBAND) &&
        (fabsf(derivative) < ARRIVE_SPEED_THRESH) &&
        (fabsf(ctrl->profile_velocity) < ARRIVE_SPEED_THRESH * 100.0f))
    {
        motor_ctrl_set_speed(ctrl, 0);
        ctrl->status_code = MOTOR_STATUS_ARRIVED;
        ctrl->stall_counter = 0U;
        ctrl->is_startup_phase = false;
        ctrl->profile_velocity = 0.0f;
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

        output = (ctrl->kp * error) + (ctrl->kd * derivative) +
                 (TRAJ_VEL_FF_GAIN * ctrl->profile_velocity);

        if (ctrl->is_startup_phase)
        {
            int startup_pwm;
            int pd_mag = (int)fabsf(output);
            int kick_pwm;

            /* Kick phase: short high PWM burst to break static friction.
             * The kick direction follows the PD output sign so the initial
             * pulse pushes toward the target. */
            ctrl->kick_counter += CONTROL_LOOP_MS;
            kick_pwm = (output < 0.0f) ? -STARTUP_KICK_PWM : STARTUP_KICK_PWM;

            if (ctrl->kick_counter <= STARTUP_KICK_MS)
            {
                output = (float)kick_pwm;
                motor_ctrl_set_speed(ctrl, (int)output);
                ctrl->previous_error = error;
                ctrl->last_angle = now_angle;
                return state_changed;
            }

            /* After kick: ramp PWM from STARTUP_INITIAL_PWM */
            startup_pwm = STARTUP_INITIAL_PWM +
                          (int)((ctrl->startup_counter - STARTUP_KICK_MS) /
                                CONTROL_LOOP_MS) * STARTUP_PWM_STEP;

            if (pd_mag > ctrl->set_speed)
            {
                pd_mag = ctrl->set_speed;
            }
            if (startup_pwm > ctrl->set_speed)
            {
                startup_pwm = ctrl->set_speed;
            }

            if (startup_pwm < pd_mag)
            {
                startup_pwm = pd_mag;
            }

            if (output < 0.0f)
            {
                startup_pwm = -startup_pwm;
            }
            output = (float)startup_pwm;
        }
        else
        {
            if ((output > 0.0f) && (output < (float)ctrl->min_pwm))
            {
                output = (float)ctrl->min_pwm;
            }
            else if ((output < 0.0f) && (output > -(float)ctrl->min_pwm))
            {
                output = -(float)ctrl->min_pwm;
            }

            if ((fabsf(pos_err) > POSITION_ARRIVE_DEADBAND) &&
                (fabsf(pos_err) <= POSITION_TOLERANCE))
            {
                float creep = (pos_err > 0.0f) ? (float)ctrl->min_pwm : -(float)ctrl->min_pwm;
                if ((fabsf(output) < fabsf(creep)) || ((output * pos_err) < 0.0f))
                {
                    output = creep;
                }
            }
        }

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

    ctrl->previous_error = error;
    ctrl->last_angle = now_angle;
    return state_changed;
}
