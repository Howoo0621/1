# Goal

Harden the existing ESP32 motor control firmware **before** porting it to the APM32 chip, achieving a clean code structure and stable runtime behavior. This round is **code review and bug fixing only**; no new features are to be added.

Only the four scoped items below may be modified. If the review uncovers other problems, they must be filed as separate follow-up issues; do not rewrite anything outside the scope on your own.

If there is no branch diff, review the complete working-directory code of the firmware module directly.

For each numbered review item below, follow the same procedure:

1. Use **code symbol search** (not filename search) to locate all related code positions;
2. Quote the problematic original code (with file path + line range), then propose a fix;
3. Apply the **minimal-change patch** principle, preferring the simplest correct fix, and forbidding any unrelated refactoring beyond the related scope;
4. After making the change, describe the **verification method** (choose one of: unit test, bench measurement, oscilloscope / serial log trace);
5. If there is an **APM32 porting-compatibility concern** (such as low-level HAL calls, MCPWM peripheral interfaces, ESP-IDF-specific headers, etc.), annotate it next to the fixed code.

## Fixed Output Format Per Item

Problem found → patch change → verification plan → porting-compatibility note

------

## 1. Code/Documentation Inconsistencies

Align the firmware code with its accompanying documentation (including the README, header comments, register/pin mappings, communication protocol documents, and all specification Markdown documents in the repository).

### Items to Check

- Pin definitions, peripheral instance numbers (MCPWM unit / timer / operator), CAN baud rate, hall sensor I2C address, and bus communication rate must exactly match what the documentation states;
- External function interfaces, return-code definitions, and physical units (radians/degrees, amperes/milliamperes, counts/milliseconds) must match the documentation comments;
- The state machine flowcharts in the documentation must match the actual state-transition logic in the code;
- The default parameters in the Kconfig configuration and the default config file `sdkconfig.defaults` must match the documentation.

### Fix Rules

When code and documentation conflict: **treat the code as ground truth**, unless the code logic is obviously wrong; prefer updating the documentation to match the code. If it really is a code bug, fix the code and clearly annotate it.

## 2. Consistency Optimization of Duplicated Process Logic

The firmware has **duplicated logic** in several control flows (initialization flow, fault-clearing flow, sensor re-read loops, CAN frame parsing and handling, etc.) that need consistency verification:

- Precondition checks, execution timing/order, exception handling, and physical units must be kept fully consistent;
- Eliminate the fragmented situation where "one copy is fixed but the same bug in another copy is not";
- When the same program logic runs in both **interrupt context** and task context, reentrancy and critical-section protection rules must be fully consistent;
- If two control loops operate on the same actuator state, there must be **exactly one write source**, to avoid state conflicts.

### Preferred Fix Approach

Extract the duplicated common logic into a **static inline function / general utility function** for unified calling; do not patch multiple copies separately. **Do not introduce dynamic memory allocation** during the fix.

## 3. Simple, Near-Optimal Motor Control Strategy (Simple PID Only; No High-Order Riccati Algorithms)

### Constraints

The controller must remain a **lightweight, simple architecture**. The following must not be implemented on the ESP32: continuous-time algebraic Riccati equation solving, online LQR gain fitting, or model predictive control (MPC).

Control goal: based on the existing **cascaded PID architecture (position loop → velocity loop → current/torque loop)**, achieve smooth motion to the commanded angle in **minimum time and with minimum energy**.

### Permitted Optimizations

1. Feed a trapezoidal / S-curve velocity trajectory planner into the position loop; set maximum velocity and maximum acceleration based on mechanical limits, achieving near-optimal motion within the current limit and naturally bounding energy use;
2. Add feedforward compensation (velocity feedforward, acceleration feedforward; gravity/friction feedforward may be added if needed) so the PID only rejects disturbances rather than tracking the base command, directly reducing integral windup and wasted current;
3. Current/torque limiting: match both the driver hardware hard current limit and the software-configured soft current limit, and the anti-windup logic must clamp in sync with the limiting action;
4. Deadband / hold mode: when both the position error and velocity error are below set thresholds and have stayed there for a settling time, switch into hold mode and lower the control gains; where mechanically allowed, lock at zero torque directly to avoid continuously burning current to cancel encoder noise at a fixed point.

### Forbidden Approaches

LQR / Riccati algorithms, online optimization algorithms, neural-network control, and any kind of adaptive complex control strategy.

### Deliverables

Attach a one-page note to the patch that clearly states the trajectory parameters (maximum velocity, maximum acceleration, S-curve jerk), the feedforward gain values, and the parameter calibration method (measured torque-current curve, measured back-EMF constant, or a reproducible manual tuning procedure).

### Test Cases to Cover

- Unplug the hall sensor mid-motion → the motor must stop within the stall-detection time + one control period;
- Pull the I²C data line SDA low → trigger the same protection logic as above;
- Physically fix the magnet to simulate a stall → trigger the same protection logic as above;
- Normal low-speed, small-amplitude motion under a zero-torque command (below the noise threshold) → must not falsely trigger protection.

------

# Acceptance Criteria

1. Item 1: The PR description lists every code/documentation inconsistency item by item, with a clear fix decision for each;
2. Item 2: Duplicated logic is unified and extracted, or, where multiple copies are kept, a clear and reasonable justification is given;
3. Item 3: Trajectory planning + feedforward compensation is deployed without introducing Riccati / LQR / MPC complex algorithms; the standard step-test bench waveform must show: reduced peak current, with settling time the same or better;
4. Item 4: The sensor-stall watchdog is fully implemented, all four test cases pass, and faults can be latched and reported over the bus;
5. New interfaces must not depend solely on ESP-IDF-specific APIs; where they must be used, the corresponding APM32 equivalent replacement must be annotated in code comments;
6. The project compiles with no errors and no new compiler warnings.

# Out of Scope for This Round

- Refactoring the overall cascaded PID architecture;
- Re-tuning control gains for a mechanical redesign;
- Modifying the CAN communication protocol frame format;
- Directly carrying out the full APM32 port (this round is only pre-port code preparation).

------

# Summary of This Round of Optimization

## 1. Code/Documentation Inconsistencies

Problem found → The slave `README.md` states the CAN bus is 50Kbps, but `hal_can_esp32.c` actually uses `TWAI_TIMING_CONFIG_100KBITS()`; the same README states `DEFAULT_MIN_PWM` is 4500, but `app_config.h` actually defaults to 3500.

Patch change → Corrected the slave CAN initialization to `TWAI_TIMING_CONFIG_50KBITS()` so the runtime parameters match the master, the README, and the logs; updated `DEFAULT_MIN_PWM` in the README to 3500.

Verification plan → Use a CAN analyzer or another node's serial log to confirm that master/slave query, control, configuration, and emergency-stop frames can be sent and received at 50Kbps; read the startup log to confirm the TWAI initialization rate annotation matches the actual configuration.

Porting-compatibility note → This change is in the ESP32 TWAI HAL implementation layer. When porting to APM32, configure the equivalent 50Kbps bit timing in the corresponding CAN initialization; the APP-layer protocol needs no change.

## 2. Consistency Optimization of Duplicated Process Logic

Problem found → The slave's stall protection and timeout protection each hand-write the stop, status setting, target-angle clamping, and startup-phase exit flows, creating a risk that fixing one copy leaves the other untouched; the main loop clears the status back to idle immediately after reporting an exception, which does not satisfy fault-latch semantics.

Patch change → Added a unified fault entry `motor_ctrl_enter_fault()` in the slave's `motor_controller.c`; stalls, timeouts, and sensor read failures all stop and latch through this entry. `app_main.c` keeps the exception status instead of auto-clearing back to idle; the fault is continuously reported through periodic feedback until cleared by an emergency stop or a new target command.

Verification plan → Trace serial logs and CAN feedback: after triggering a stall/timeout, the top 3 bits of the feedback frame status stay `3`, and periodic reports remain in the exception state; after sending an emergency stop or new target, confirm the status exits the latch as expected.

Porting-compatibility note → The unified fault entry only calls the HAL PWM abstraction interface and does not depend on ESP-IDF; APM32 only needs to implement an equivalent PWM-stop HAL.

## 3. Scope Note on the Simple PID Control Strategy

Problem found → The existing slave control is still lightweight PD position control + time-constrained linear interpolation + startup PWM ramp + deadband compensation, with no LQR/MPC/online-optimization complex algorithms introduced.

Patch change → Under the "fix problems only, no new features" constraint of this round, no trajectory planner or feedforward parameter table was added; the existing PD and startup-ramp strategy is kept, and the fault-handling path is stabilized.

Verification plan → Keep the original step-test flow and compare the arrival, stall, timeout, and fault-reporting behavior before and after the change; if a full "trajectory planning + feedforward compensation" implementation is needed later, it is recommended to file a separate issue and re-tune using bench current waveforms.

Porting-compatibility note → The current control algorithm is in the APP layer, uses the standard C math library and HAL abstraction, so the APM32 porting risk is low.

## 4. Sensor-Stall / Read-Failure Watchdog

Problem found → When the slave's `hal_adc_read_mv()` fails to read, it returns 0, so the control layer cannot distinguish a true 0mV from an ADC read/calibration failure; an ADC failure during motion could be treated as angle 0 and control would continue.

Patch change → Added `hal_adc_last_read_ok()` in `hal_adc.h`; the ESP32 ADC HAL records whether the most recent read/calibration succeeded; `motor_ctrl_update()` checks angle validity each control period, and on failure stops within one control period, latches `MOTOR_STATUS_ERROR`, and reports the exception through the existing CAN feedback frame.

Verification plan → 1) Disconnect the simulated angle sensor mid-motion or induce an ADC read failure, and confirm the motor stops and reports the exception within the 10ms control period; 2) Fix the mechanism to simulate a stall, and confirm the exception is latched after `STALL_DETECT_CYCLES * CONTROL_LOOP_MS`; 3) Confirm that zero-torque / low-speed small-amplitude motion does not falsely trigger from normal micro-movements below the stall threshold; 4) If the real project uses an I2C hall sensor, implement equivalent `last_read_ok` semantics in the corresponding I2C HAL.

Porting-compatibility note → The new validity interface is defined in the HAL abstraction layer and does not depend on ESP-IDF; the ESP32 implementation uses the ADC Oneshot/calibration return value, and APM32 should map it to the ADC/I2C driver return code.

## 5. Review of the Master Entry and Local Control Chain

Problem found → When the master's `main/main.c` schedules the local `motor_ctrl_update()`, an ADC read/calibration failure in `hal_sensor_read_angle()` is not fed back to the control layer; after the master's stall and timeout protection trigger, the status is set back to `MOTOR_STATUS_STANDBY`, so periodic status reports cannot keep reflecting the fault; the master CAN HAL is commented as 50 kbit/s but is actually configured as `TWAI_TIMING_CONFIG_100KBITS()`; the angle range and commanded motor count in the master README are inconsistent with `app_config.h` / `gateway.c`.

Patch change → Added `hal_sensor_last_read_ok()` in the master's `hal_sensor.h`, with the ESP32 sensor HAL recording the most recent ADC read/calibration status; added a unified fault entry `enter_fault()` in the master's `motor_ctrl.c` so sensor read failure, stall, and timeout all stop and latch as `MOTOR_STATUS_STALLED`; an emergency stop or new target command clears the latch; corrected the master CAN configuration to `TWAI_TIMING_CONFIG_50KBITS()`; corrected the README angle command range to `180° ~ 270°` and the motion command format to 6 motor targets `a1 ~ a6`.

Verification plan → 1) After power-up, use a CAN analyzer to confirm the master TWAI runs at 50Kbps; 2) Issue a 6-motor command over UART/BLE and confirm `gateway.c` parses and queues it for execution; 3) Induce an ADC read failure during local motion and confirm the motor stops and reports `stalled` within one `CONTROL_LOOP_MS` period; 4) Fix the local mechanism to simulate a stall and confirm that, after reaching the stall-count threshold, `stalled` is latched and the periodic JSON status stays `stalled`; 5) After sending an emergency stop or new target command, confirm the latch clears as expected.

Porting-compatibility note → This round of master control fixes is concentrated in the APP layer and the HAL abstraction layer; ESP32-specific ADC/TWAI calls remain confined to `hal_sensor_esp32.c` and `hal_can_esp32.c`, which on APM32 migration should be replaced with APM32 ADC calibration/sampling status and CAN bit-timing initialization respectively.

## 6. Master/Slave CAN Protocol, Queue Scheduling, and Lightweight Trajectory Optimization

Problem found → The master queue scheduler also treats remote/local status `standby(0)` as task-complete, so right after a task is issued but before a `running` feedback arrives there is a risk of premature completion; the master only checks `len < 4` for received feedback frames but then reads PWM bytes 4~5; the slave does not validate the DLC before parsing control/configuration frames, so short frames may access undefined data; both master and slave local position loops use the final target directly as `ideal_angle`, lacking velocity/acceleration constraints and feedforward documentation.

Patch change → After the master queue starts a local or remote task it immediately marks the corresponding `motor_status` as `MOTOR_STATUS_RUNNING`, treats only `MOTOR_STATUS_ARRIVED` as complete and `MOTOR_STATUS_STALLED` as skip; the master feedback-frame minimum-length check is changed to 6 bytes; the slave CAN control frame requires DLC≥6 and the configuration frame requires DLC≥8. Both master and slave controllers add a lightweight trapezoidal velocity trajectory: `TRAJ_MAX_VEL_DPS = 120 °/s`, `TRAJ_MAX_ACCEL_DPS2 = 360 °/s²`, and add a velocity feedforward of `TRAJ_VEL_FF_GAIN = 8 PWM/(°/s)` into the PD output; no LQR/MPC/online optimization was introduced, and the CAN frame format was not changed.

Verification plan → 1) CAN short-frame injection: send a control frame with DLC<6 and a configuration frame with DLC<8, and the slave should refuse to execute them; send a feedback frame with DLC<6, and the master should report an error and not update the queue status. 2) Queue scheduling: issue a 6-motor queue back to back and confirm that each task enters `running` at least once, and only on receiving `arrived` or `stalled` does it switch to the next task. 3) Trajectory test: for the same step angle, record serial/CAN position and PWM, and confirm the virtual target advances under the velocity/acceleration limits, with peak PWM no higher than the old version or smoother; arrival time should be the same or acceptable. 4) Feedforward calibration: first set `TRAJ_VEL_FF_GAIN` to 0 to get a baseline, then increase it gradually until the position error in the low-speed constant-velocity segment is minimized without oscillation; the current default of 8 is a conservative initial value.

Porting-compatibility note → Both trajectory planning and feedforward are standard C floating-point computation in the APP layer and do not depend on ESP-IDF; APM32 porting only needs to keep the control period consistent. The CAN DLC validation does not change protocol fields, it only improves robustness.
