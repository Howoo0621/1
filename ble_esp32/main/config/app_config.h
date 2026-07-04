#pragma once

/*
 * Application-layer configuration parameters.
 * These parameters describe the control algorithm, protocol constraints, and
 * default runtime behavior; in principle they are independent of the specific
 * hardware platform.
 */

/** @brief Minimum mechanical angle after self-calibration, in degrees. */
#define ANGLE_CALIB_MIN_DEG     0.0f

/** @brief Maximum mechanical angle after self-calibration, in degrees. */
#define ANGLE_CALIB_MAX_DEG     75.0f

/** @brief Margin from the mechanical limit on the reverse end (small-angle side), in degrees; calibration may still use the full travel. */
#define ANGLE_LIMIT_MARGIN_REV_DEG  1.5f

/** @brief Margin from the mechanical limit on the forward end (large-angle side), in degrees; calibration may still use the full travel. */
#define ANGLE_LIMIT_MARGIN_FWD_DEG  3.5f

/** @brief Minimum angle allowed during normal operation, in degrees. */
#define ANGLE_OP_MIN_DEG        (ANGLE_CALIB_MIN_DEG + ANGLE_LIMIT_MARGIN_REV_DEG)

/** @brief Maximum angle allowed during normal operation, in degrees. */
#define ANGLE_OP_MAX_DEG        (ANGLE_CALIB_MAX_DEG - ANGLE_LIMIT_MARGIN_FWD_DEG)

/** @brief Angle to which the forward limit position is mapped during self-calibration, in degrees. */
#define ANGLE_CALIB_FORWARD_LIMIT_DEG  ANGLE_CALIB_MAX_DEG

/** @brief Angle to which the reverse limit position is mapped during self-calibration, in degrees. */
#define ANGLE_CALIB_REVERSE_LIMIT_DEG  ANGLE_CALIB_MIN_DEG

/** @brief Open-loop PWM for self-calibration; positive drives forward, negative drives reverse. */
#define ANGLE_CALIB_PWM         4800

/** @brief Number of consecutive cycles for stall detection during self-calibration. */
#define ANGLE_CALIB_STALL_CYCLES  50

/** @brief Angle-change threshold for stall detection during self-calibration, in degrees per cycle. */
#define ANGLE_CALIB_STALL_DELTA_DEG  0.02f

/** @brief Maximum time for single-direction motion during self-calibration, in milliseconds. */
#define ANGLE_CALIB_TIMEOUT_MS  15000

/** @brief Startup time after self-calibration begins during which stall detection is ignored, in milliseconds. */
#define ANGLE_CALIB_SETTLE_MS   500

/** @brief Minimum raw-angle span between the two ends during self-calibration; too small indicates an invalid calibration. */
#define ANGLE_CALIB_MIN_RAW_SPAN  5.0f

/** @brief Proportional gain of the PD position controller; larger error yields larger PWM output. */
#define MOTOR_KP                500.0f

/** @brief Derivative gain of the PD position controller; suppresses excessive speed and reduces overshoot. */
#define MOTOR_KD                50.0f

/** @brief Maximum velocity for trapezoidal velocity planning, in degrees per second. */
#define TRAJ_MAX_VEL_DPS        120.0f

/** @brief Maximum acceleration for trapezoidal velocity planning, in degrees per second^2. */
#define TRAJ_MAX_ACCEL_DPS2     360.0f

/** @brief Velocity feedforward gain, in PWM per (degree per second). */
#define TRAJ_VEL_FF_GAIN        8.0f

/** @brief Allowed target-angle error (outer band), in degrees; stopping within this range is considered success and may be slightly larger than the actual stopping precision. */
#define MOTOR_ALLOW_ERROR       1.5f

/** @brief Arrival stopping deadband (inner band), in degrees; used by the trajectory and stop decision to avoid stopping early at the outer-band boundary. Must be smaller than MOTOR_ALLOW_ERROR. */
#define MOTOR_ARRIVE_DEADBAND   0.3f

/** @brief Default maximum motion speed, using the abstract PWM scale, ranging from 0 to MOTOR_MAX_PWM. */
#define MOTOR_DEFAULT_MAX_SPEED 8000

/** @brief Maximum abstract PWM value of the motor driver; positive drives forward, negative drives reverse. */
#define MOTOR_MAX_PWM           10000

/** @brief Main control loop period, in milliseconds. */
#define CONTROL_LOOP_MS         10

/** @brief Default motion timeout, in seconds; if the target is still not reached after this time, protection is triggered. */
#define DEFAULT_TIMEOUT_S       6

/** @brief Default status reporting interval, in seconds. */
#define DEFAULT_REPORT_S        1

/** @brief Consecutive-count threshold for stall detection; each count corresponds to one CONTROL_LOOP_MS period. */
#define STALL_DETECT_CYCLES     200

/** @brief Derivative threshold for stall detection; if the angle change is below this value and the target is not reached, a stall is suspected. */
#define STALL_DERIV_THRESHOLD   0.2f

/** @brief Consecutive-count threshold for stall detection during the startup phase (more lenient). */
#define STALL_DETECT_CYCLES_STARTUP  300

/** @brief Derivative threshold for stall detection during the startup phase (more lenient). */
#define STALL_DERIV_THRESHOLD_STARTUP  0.1f

/** @brief Derivative threshold for arrival detection; if the angle change is below this value, the motor is considered essentially stationary. */
#define ARRIVE_DERIV_THRESHOLD  0.1f

/** @brief Default limit on the height-value difference between adjacent motors, in height units 0-254; prevents abrupt changes in mechanism posture. */
#define DEFAULT_MAX_DIFF        20.0f

/** @brief Default asynchronous dispatch delay for multiple motors, in milliseconds; used to stagger node actions. */
#define DEFAULT_ASYNC_DELAY     50

/** @brief Default start interval between adjacent motors, in milliseconds; used to lower the current peak. */
#define DEFAULT_MOTOR_START_DELAY  800

/** @brief Default minimum effective PWM; used to overcome motor static friction and the driver deadband. */
#define DEFAULT_MIN_PWM         3500

/** @brief Initial PWM value during the startup phase, for a smooth start. */
#define STARTUP_INITIAL_PWM     2500

/** @brief Duration of the startup phase, in milliseconds. */
#define STARTUP_PHASE_MS        300

/** @brief PWM increment per control period during the startup phase. */
#define STARTUP_PWM_STEP        200

/** @brief Startup-success threshold; an angle change exceeding this value indicates a successful start. */
#define STARTUP_SUCCESS_THRESHOLD  0.5f

/** @brief Minimum value allowed for an angle command from the host, in degrees (includes the limit margin; for internal use). */
#define ANGLE_CMD_MIN           ANGLE_OP_MIN_DEG

/** @brief Maximum value allowed for an angle command from the host, in degrees (includes the limit margin; for internal use). */
#define ANGLE_CMD_MAX           ANGLE_OP_MAX_DEG

/** @brief Total number of motors participating in coordinated control in the system. */
#define MOTOR_TOTAL_COUNT       6

/** @brief CAN config-frame extended command: trigger the target node to re-run angle calibration. */
#define CAN_CONFIG_CMD_CALIBRATE  0xA5

/** @brief CAN event-frame extended command: node reports the angle-calibration result. */
#define CAN_EVENT_CMD_CALIBRATION_RESULT  0xA6

/** @brief CAN event-frame extended command: node reports that a given direction reached its limit during calibration. */
#define CAN_EVENT_CMD_CALIBRATION_LIMIT   0xA7

/** @brief CAN event-frame extended command: node reports its APM32 app firmware version. */
#define CAN_EVENT_CMD_APP_VERSION         0xA8

/** @brief CAN config-frame extended command: request an APM32 app firmware version report. */
#define CAN_CONFIG_CMD_REPORT_VERSION     0xB3

/** @brief CAN id of the gateway/master, also used as the broadcast id to all slave nodes. */
#define MASTER_CAN_ID           0x000u

/** @brief Base CAN id of the motor nodes; motor N (1..MOTOR_TOTAL_COUNT) uses CAN id CAN_MOTOR_ID_BASE + N. */
#define CAN_MOTOR_ID_BASE       0x100u

/* ---- Master-driven node-id enumeration (must match the APM32 slave) -------
 * The master assigns each slave its id. ENUM_POLL roll-calls; provisioned
 * slaves answer ENUM_ACK(id, uid). ENUM_OFFER(id) lets an unprovisioned slave
 * take that id; ENUM_ASSIGN(id, target_uid) relocates a specific slave to
 * resolve a duplicate claim. UID is the slave's 32-bit chip id, so the master
 * can tell boards apart and address one specifically. Clear of the motor
 * protocol (0x000/0x001-0x0NN/0x100+id) and the OTA bootloader (0x7DD/0x7DE). */
#define CAN_STD_ID_ENUM_OFFER   0x7E0u   /* master -> bus: data[0]=offered id        */
#define CAN_STD_ID_ENUM_ACK     0x7E1u   /* slave  -> master: [0]=id [1..4]=uid32    */
#define CAN_STD_ID_ENUM_ASSIGN  0x7E2u   /* master -> bus: [0]=id [1..4]=target uid32 */
#define CAN_STD_ID_ENUM_POLL    0x7E3u   /* master -> bus: roll-call (no payload)     */
