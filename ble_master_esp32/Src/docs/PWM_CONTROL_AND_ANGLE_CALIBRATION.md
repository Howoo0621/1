# PWM Control and Angle Calibration Notes

This document describes the **closed-loop position PWM control logic** and the **angle self-calibration mapping** in the DC motor system, based on the current code (master `ble_master_esp32` and slave `DC_motor_slave`). The master node (ID 1) and the slave nodes (IDs 2-6) use the same position control algorithm.

**Main source files:**

| Module | Path |
|--------|------|
| Master position control | `ble_master_esp32/main/app/motor_ctrl.c` |
| Slave position control | `DC_motor_slave/main/app/motor_controller.c` |
| Master PWM driver | `ble_master_esp32/main/hal/hal_motor_esp32.c` |
| Master angle calibration | `ble_master_esp32/main/app/angle_calibration.c` |
| Master angle mapping | `ble_master_esp32/main/hal/hal_sensor_esp32.c` |
| Slave angle mapping | `DC_motor_slave/main/hal/esp32/hal_encoder_esp32.c` |
| Application parameters | `ble_master_esp32/main/config/app_config.h`, `DC_motor_slave/main/app/app_config.h` |

---

## 1. Control Architecture Overview

The main loop period is **10 ms** (`CONTROL_LOOP_MS`). Each period calls `motor_ctrl_update()` (master) or `motor_ctrl_update()` (slave) to compute one PWM output.

```mermaid
flowchart TD
    A[target_angle] --> B[trapezoidal trajectory: ideal_angle / profile_velocity]
    B --> C["PD + velocity feedforward<br/>output = Kp·error + Kd·derivative + FF·profile_velocity"]
    C --> D{startup phase?}
    D -->|yes| E[ramped PWM overrides PD output]
    D -->|no| F[deadband comp min_pwm + outer-ring creep]
    E --> G["clamp ±max_speed / set_speed"]
    F --> G
    G --> H["hal_motor_set_speed / hal_pwm_set_speed<br/>→ MCPWM duty cycle"]
    I[sensor now_angle] --> C
    I --> J[arrival / stall / timeout decision]
```

**Core control quantities:**

- `target_angle`: the final target of this motion (degrees)
- `ideal_angle`: the "angle that should be reached now" output by the trapezoidal trajectory planner
- `now_angle`: the mechanical angle after calibration mapping (`hal_sensor_read_angle` / `hal_encoder_read_angle`)
- `error = ideal_angle - now_angle`: the trajectory tracking error (not chasing the final target directly)

---

## 2. PWM Control Logic (Position Mode)

### 2.1 PD + Velocity Feedforward

During normal operation (non-startup phase), each period computes:

```
output = Kp × error + Kd × derivative + TRAJ_VEL_FF_GAIN × profile_velocity
```

where:

- `error = ideal_angle - now_angle`
- `derivative = error - previous_error` (once per 10 ms, equivalent to the rate of change of error)
- `profile_velocity`: the current velocity of the trapezoidal trajectory (degrees/second)

**Default parameters (master `app_config.h`):**

| Parameter | Macro | Default | Meaning |
|-----------|-------|---------|---------|
| Proportional gain | `MOTOR_KP` | 500 | The larger the error, the larger the PWM |
| Derivative gain | `MOTOR_KD` | 50 | Damps overshoot and excessive speed |
| Velocity feedforward | `TRAJ_VEL_FF_GAIN` | 8 | degrees/second → abstract PWM value |
| Maximum PWM | `MOTOR_MAX_PWM` | 10000 | Software speed limit |
| Default motion speed limit | `MOTOR_DEFAULT_MAX_SPEED` | 8000 | Default `max_speed` per command |
| Minimum effective PWM | `DEFAULT_MIN_PWM` | 3500 | Deadband compensation (configurable via NVS/CAN) |

The final output is clamped within `±current_set_speed` (or the slave's `±set_speed`) and never exceeds `±MOTOR_MAX_PWM`.

### 2.2 Trapezoidal Trajectory Planning

`update_profile()` updates `ideal_angle` and `profile_velocity` every 10 ms:

| Parameter | Macro | Default |
|-----------|-------|---------|
| Maximum velocity | `TRAJ_MAX_VEL_DPS` | 120 °/s |
| Maximum acceleration | `TRAJ_MAX_ACCEL_DPS2` | 360 °/s² |

**Behavior in brief:**

1. Determine direction from the remaining distance `target_angle - ideal_angle`.
2. If the remaining distance is greater than the braking distance \(v^2 / (2a)\), accelerate; otherwise decelerate.
3. Velocity is clamped to `[0, TRAJ_MAX_VEL_DPS]`, and `ideal_angle += profile_velocity × dt`.
4. When close to the target and the velocity is very small, `ideal_angle` is locked to `target_angle`.

"Where the motor should go" is decided by `ideal_angle`; the PD loop is responsible for pulling the actual angle onto the trajectory.

### 2.3 Operating Phases and PWM Changes

| Phase | Trigger condition | Motor / PWM behavior |
|-------|-------------------|----------------------|
| **Standby** | `motor_ctrl_stop()` or no target issued | PWM = 0, `STANDBY` |
| **New target received** | `motor_ctrl_set_target()` | Enter `RUNNING`, `is_startup_phase = 1`, trajectory reset from the current angle |
| **Startup phase** | Up to 300 ms by default, or per-cycle angle change > 0.5° | **PD result is not used**; PWM starts at 2500 and increases by +200 every 10 ms, in the direction of the target, and does not exceed the PD estimate or `max_speed` |
| **Normal motion** | After exiting the startup phase | PD + feedforward follow the trajectory; clamped to `±max_speed` |
| **Deadband compensation** | Non-startup and \|output\| < min_pwm | Raised to ±min_pwm to overcome static friction |
| **Outer-ring creep** | Error in (0.3°, 1.5°] | Forced to at least ±min_pwm toward the target, to avoid stopping early at the tolerance edge |
| **Arrived** | \|target−current\| ≤ 0.3° and very small rate of change / trajectory velocity | PWM → 0, status `ARRIVED` |
| **Stall protection** | Error > 1.5° and angle barely moving, consecutive count exceeds threshold | PWM → 0, status `STALLED` |
| **Timeout** | Motion time > configured timeout (default 6 s) | PWM → 0, `STALLED` |
| **Sensor failure** | Invalid angle read | Stop immediately as protection |

**Startup-phase PWM formula:**

```
startup_pwm = STARTUP_INITIAL_PWM + (startup_counter / CONTROL_LOOP_MS) × STARTUP_PWM_STEP
```

| Startup-related parameter | Value |
|---------------------------|-------|
| `STARTUP_INITIAL_PWM` | 2500 |
| `STARTUP_PWM_STEP` | 200 / cycle |
| `STARTUP_PHASE_MS` | 300 ms |
| `STARTUP_SUCCESS_THRESHOLD` | 0.5° / cycle |

**Arrival and tolerance:**

| Concept | Macro | Value |
|---------|-------|-------|
| Inner deadband (trajectory/stop) | `MOTOR_ARRIVE_DEADBAND` | 0.3° |
| Outer tolerance (upper bound of creep zone) | `MOTOR_ALLOW_ERROR` | 1.5° |
| Arrival derivative threshold | `ARRIVE_DERIV_THRESHOLD` | 0.1 |

### 2.4 Abstract PWM → Hardware H-Bridge

Software uses an abstract speed value of **-10000 ~ +10000**; the HAL converts it into an MCPWM compare value:

```
compare_val = |speed| × MOTOR_MCPWM_PERIOD_TICKS / MOTOR_MAX_PWM
```

| Hardware parameter | Value |
|--------------------|-------|
| `MOTOR_MCPWM_RESOLUTION_HZ` | 10 MHz |
| `MOTOR_MCPWM_PERIOD_TICKS` | 2000 → PWM frequency about 5 kHz |
| Full-speed compare | 2000 (100% duty cycle on one side) |

**Direction:**

- `speed > 0`: PWM on pin A, pin B forced low (forward)
- `speed < 0`: PWM on pin B, pin A forced low (reverse)
- `speed = 0`: both A and B forced low (brake/idle)

**Conclusion:** the larger the PWM value, the higher the duty cycle on one bridge arm and the higher the torque; the sign decides forward/reverse rotation.

### 2.5 Slave Differences

The slave's `motor_controller.c` uses the same algorithm as the master, with slightly extended sub-modes:

- `SUB_MODE_POSITION`: closed-loop position (same as the master)
- `SUB_MODE_SPEED`: open-loop fixed speed, directly using `set_speed`
- `SUB_MODE_TIMED`: timed mode; internally still uses position logic but limits the speed to full speed

Example of constant-name correspondence: master `MOTOR_ARRIVE_DEADBAND` ↔ slave `POSITION_ARRIVE_DEADBAND` (both 0.3°).

---

## 3. Angle Calibration and Mapping

### 3.1 Raw Sensor Reading

The MT6701 is read over I2C as a 14-bit angle count:

```
raw_angle = (raw_count / 16384) × 360°    // range about 0 ~ 360°
```

- During **calibration**, `hal_sensor_read_raw_angle` / `hal_encoder_read_raw_angle` are used (**without mapping**).
- During **normal operation**, `hal_sensor_read_angle` / `hal_encoder_read_angle` are used (**with mapping**).

### 3.2 Self-Calibration Procedure

At power-up, `angle_calibration_load_or_run()` is called: it loads from NVS first, and if invalid runs `angle_calibration_run()`.

**Steps:**

1. `clear_angle_map()`, clearing the mapping.
2. **Forward rotation**: fixed PWM `+ANGLE_CALIB_PWM` (4800), pushing to the mechanical forward limit.
3. After stalling, record `raw_at_forward_limit`.
4. **Reverse rotation**: fixed PWM `-ANGLE_CALIB_PWM`, pushing to the mechanical reverse limit.
5. After stalling, record `raw_at_reverse_limit`.
6. Build the mapping and write it to NVS.

**Stall detection (calibration-specific):**

| Parameter | Value |
|-----------|-------|
| Startup ignore time | `ANGLE_CALIB_SETTLE_MS` = 500 ms |
| Angle change threshold | `ANGLE_CALIB_STALL_DELTA_DEG` = 0.02° / cycle |
| Consecutive cycle count | `ANGLE_CALIB_STALL_CYCLES` = 50 (about 500 ms) |
| Single-direction timeout | `ANGLE_CALIB_TIMEOUT_MS` = 15000 ms |

After a stall is detected: PWM drops to 1/9 → motor stops → the raw angle is read once more as the limit value for that end.

### 3.3 Mapping Formula

After calibration completes, this is called:

```c
hal_sensor_set_angle_map(
    raw_at_reverse_limit,   // reverse-limit raw angle → mapped to 0°
    raw_at_forward_limit,   // forward-limit raw angle → mapped to 75°
    ANGLE_CALIB_REVERSE_LIMIT_DEG,  // 0°
    ANGLE_CALIB_FORWARD_LIMIT_DEG   // 75°
);
```

**Linear proportional mapping:**

```
span = signed_angle_delta(raw_rev, raw_fwd)   // normalized to (-180, 180] when crossing 0°/360°
ratio = clamp( signed_angle_delta(raw_rev, raw) / span, 0, 1 )
mapped_angle = 0° + ratio × 75°
```

That is: the reverse-limit raw angle → **0°**, the forward-limit raw angle → **75°**, with linear interpolation in between by travel ratio.

**Validity:** the raw-angle span between the two ends must be ≥ `ANGLE_CALIB_MIN_RAW_SPAN` (5°), otherwise the mapping fails.

**NVS storage:** both end raw angles are stored as ×100 integers (`cal_rev_x100`, `cal_fwd_x100`), magic = `0x43414C31`.

### 3.4 Calibration Angle vs. Operating Angle

| Concept | Angle range | Description |
|---------|-------------|-------------|
| Calibration mapping range | 0° ~ 75° | Both ends of the full mechanical travel |
| Normal operating command range | 3.5° ~ 72.5° | `ANGLE_OP_MIN/MAX`, with margins at both mechanical ends |
| Reverse-end margin | `ANGLE_LIMIT_MARGIN_REV_DEG` = 3.5° | |
| Forward-end margin | `ANGLE_LIMIT_MARGIN_FWD_DEG` = 2.5° | |

`motor_ctrl_set_target()` clamps the target to `ANGLE_OP_MIN_DEG` ~ `ANGLE_OP_MAX_DEG`.

---

## 4. Key Parameter Quick Reference

### 4.1 Control and Protection

| Category | Parameter | Value |
|----------|-----------|-------|
| Control period | `CONTROL_LOOP_MS` | 10 ms |
| Default timeout | `DEFAULT_TIMEOUT_S` | 6 s |
| Stall count (normal) | `STALL_DETECT_CYCLES` | 200 × 10 ms ≈ 2 s |
| Stall count (startup) | `STALL_DETECT_CYCLES_STARTUP` | 300 |
| Stall derivative threshold | `STALL_DERIV_THRESHOLD` | 0.2 |
| Calibration PWM | `ANGLE_CALIB_PWM` | ±4800 |

### 4.2 Angle and Mapping

| Category | Parameter | Value |
|----------|-----------|-------|
| Mapped mechanical angle upper limit | `ANGLE_CALIB_MAX_DEG` | 75° |
| Mapped mechanical angle lower limit | `ANGLE_CALIB_MIN_DEG` | 0° |
| Operating command lower limit | `ANGLE_OP_MIN_DEG` | 3.5° |
| Operating command upper limit | `ANGLE_OP_MAX_DEG` | 72.5° |

---

## 5. One-Sentence Summary

**During operation:** every 10 ms a trapezoidal trajectory generates `ideal_angle`, and PWM is computed with PD + velocity feedforward; the startup phase uses ramped PWM to overcome static friction; the normal phase applies deadband compensation and end-of-travel creep; finally the output is clamped and drives the H-bridge. **During calibration:** fixed PWM pushes to both mechanical limits, records the two end **raw 0~360° angles**, then **linearly maps them to 0°~75°** for use by the control loop and reporting.

---

## 6. Revision History

| Date | Notes |
|------|-------|
| 2026-05-25 | Initial version, compiled from the current implementation in `motor_ctrl.c`, `angle_calibration.c`, `hal_sensor_esp32.c`, etc. |
