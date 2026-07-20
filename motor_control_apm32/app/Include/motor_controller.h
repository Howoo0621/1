#ifndef MOTOR_CONTROLLER_H
#define MOTOR_CONTROLLER_H

#include <stdint.h>
#include <stdbool.h>
#include "app_config.h"

typedef struct
{
    float kp;               /* proportional gain */
    float ki;               /* integral gain */
    float integral;         /* accumulated integral of the position error (deg·s) */

    uint8_t sub_mode;
    uint8_t status_code;
    float target_angle;
    int16_t set_speed;
    int16_t actual_pwm;

    uint16_t stall_counter;
    float stall_anchor_angle;
    uint16_t fast_stall_counter;       /* fast-freeze counter (cycles) */
    float    fast_stall_anchor;        /* fast-freeze anchor angle (deg) */
    uint32_t timeout_counter;
    int min_pwm;                       /* static-friction estimate; bounds the integral term (anti-windup) */
    int timeout_ms;

    uint16_t startup_counter;          /* stall-detection grace timer only (does not shape PWM) */
    bool is_startup_phase;
    float last_angle;
    bool fault_latched;
    uint8_t fault_reason;

    float start_angle;
    uint16_t expected_time_ms;
    uint16_t elapsed_time_ms;

    int report_ms;
} motor_ctrl_t;

void motor_ctrl_init(motor_ctrl_t *ctrl);
float motor_ctrl_get_angle(void);
void motor_ctrl_set_speed(motor_ctrl_t *ctrl, int speed);
bool motor_ctrl_update(motor_ctrl_t *ctrl, float now_angle);
void motor_ctrl_set_target(motor_ctrl_t *ctrl, uint8_t sub_mode,
                           float angle_deg, int16_t speed_or_time);
void motor_ctrl_emergency_stop(motor_ctrl_t *ctrl);
/* Latch a protection fault (stops the motor, status -> ERROR). Used by the
 * current-based protection in the main loop. Cleared by a new target or
 * emergency stop, like the internal stall/timeout faults. */
void motor_ctrl_force_fault(motor_ctrl_t *ctrl, uint8_t reason);

#endif /* MOTOR_CONTROLLER_H */
