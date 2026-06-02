#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <stdint.h>

/* Fallback / default node id. The operational id is assigned at runtime by
 * the daisy-chain enumeration (see node_id.c) and persisted to flash; this
 * value is only used as a fallback for an un-provisioned board (e.g. before
 * its first enumeration, or by the bootloader when no id is stored yet). */
#define MY_MOTOR_ID 1U

/* ---- Daisy-chain node-id auto-enumeration (self-assign, power-on order) ----
 * Boards power up in physical/topological order via the PMOS soft-switch
 * cascade. On first boot an un-provisioned node probes the bus for the
 * highest id already claimed and claims max+1, then persists it to flash. */
#define NODE_ID_UNSET 0U
#define NODE_ID_MIN 1U
#define NODE_ID_MAX 32U
/* Each upstream node answers every probe, so traffic scales with
 * (upstream nodes) x (probes sent). At 50 kbps a 1-byte frame is ~1.3 ms, so
 * keep resends sparse: ~3 probes over the window supports chains of ~16 nodes
 * comfortably. The node only needs to hear the highest id once. */
#define NODE_ID_ENUM_WINDOW_MS 60U        /* listen window for probe replies   */
#define NODE_ID_ENUM_PROBE_RESEND_MS 20U  /* re-send probe within the window   */
#define CAN_ENUM_PROBE_MARKER 0x01U       /* probe frame data[0]               */

/* Enumeration CAN ids — clear of the motor protocol (0x000 cmd, 0x001-0x0NN
 * feedback, 0x100+id events) and the OTA bootloader (0x7DD/0x7DE). */
#define CAN_STD_ID_ENUM_PROBE 0x7E0U      /* unprovisioned node -> bus: report id */
#define CAN_STD_ID_ENUM_REPLY 0x7E1U      /* provisioned node -> bus: data[0]=id   */

#define CONTROL_LOOP_MS 10U
#define DEFAULT_REPORT_MS 1000U
#define DEFAULT_TIMEOUT_MS 6000U
#define DEFAULT_MIN_PWM 3500U
#define PWM_SPEED_LIMIT 10000U

#define ANGLE_CALIB_MIN_DEG 0.0f
#define ANGLE_CALIB_MAX_DEG 75.0f
#define ANGLE_LIMIT_MARGIN_REV_DEG 1.5f
#define ANGLE_LIMIT_MARGIN_FWD_DEG 3.5f
#define ANGLE_OP_MIN_DEG (ANGLE_CALIB_MIN_DEG + ANGLE_LIMIT_MARGIN_REV_DEG)
#define ANGLE_OP_MAX_DEG (ANGLE_CALIB_MAX_DEG - ANGLE_LIMIT_MARGIN_FWD_DEG)
#define ANGLE_CMD_MIN ANGLE_OP_MIN_DEG
#define ANGLE_CMD_MAX ANGLE_OP_MAX_DEG

#define CALIBRATION_PWM 3000
#define CALIBRATION_SETTLE_CYCLES 30U
#define CALIBRATION_STABLE_CYCLES 80U
#define CALIBRATION_MAX_CYCLES 1200U
#define CALIBRATION_RAW_STABLE_THRESHOLD 2U

#define POSITION_TOLERANCE 1.5f
#define POSITION_ARRIVE_DEADBAND 0.3f
#define PD_KP_DEFAULT 500.0f
#define PD_KD_DEFAULT 50.0f
#define TRAJ_MAX_VEL_DPS 120.0f
#define TRAJ_MAX_ACCEL_DPS2 360.0f
#define TRAJ_VEL_FF_GAIN 8.0f
#define STARTUP_INITIAL_PWM 2500
#define STARTUP_PHASE_MS 300U
#define STARTUP_PWM_STEP 200
#define STALL_DETECT_CYCLES 200U
#define STALL_DETECT_CYCLES_STARTUP 300U
#define STALL_SPEED_THRESH 0.2f
#define STALL_SPEED_THRESH_STARTUP 0.1f
#define ARRIVE_SPEED_THRESH 0.1f
#define SENSOR_ERROR_THRESHOLD 3U
#define LED_BLINK_DURATION 5U

#define CAN_CMD_QUERY 0x00U
#define CAN_CMD_CONTROL 0x01U
#define CAN_CMD_CONFIG 0x02U
#define CAN_CMD_ESTOP 0x03U
#define MASTER_CAN_ID 0x000U
#define BROADCAST_ID 0x00U

#define CAN_CONFIG_CMD_CALIBRATE 0xA5U
#define CAN_EVENT_CMD_CALIBRATION_RESULT 0xA6U
#define CAN_EVENT_CMD_CALIBRATION_LIMIT 0xA7U
/* CONFIG ext-cmd that reboots the node into the CAN bootloader for a
 * firmware-over-CAN update (sets the BKP magic, then SYSRESETREQ). */
#define CAN_CONFIG_CMD_REBOOT_BOOTLOADER 0xB0U
/* CONFIG ext-cmd that clears the persisted node id and resets the node so it
 * re-enumerates. To renumber the whole chain in topological order, broadcast
 * this and then power-cycle (a soft reset alone does not re-establish the
 * PMOS power-on ordering). */
#define CAN_CONFIG_CMD_RESET_NODE_ID 0xB1U

#define MOTOR_STATUS_IDLE 0U
#define MOTOR_STATUS_RUNNING 1U
#define MOTOR_STATUS_ARRIVED 2U
#define MOTOR_STATUS_ERROR 3U
#define MOTOR_STATUS_SENSOR_ERROR 4U

#define MOTOR_FAULT_NONE 0U
#define MOTOR_FAULT_STALL 1U
#define MOTOR_FAULT_TIMEOUT 2U
#define MOTOR_FAULT_SENSOR 3U
#define MOTOR_FAULT_OVERCURRENT 4U

/* Current-based protection thresholds (hardware spec V1.4).
 * HARDWARE FINDING (2026-06): on this worm motor the running/accelerating
 * current (peaks <0.8 A) overlaps the stall current (~0.7-0.8 A), so there is
 * no threshold that trips on a true stall yet stays clear of normal motion:
 *   - 800 mA stall / 1000 mA overcurrent -> no false trips (motion 15/15), but
 *     a held-rotor stall draws only ~0.7 A so the current path never arms; the
 *     angle-frozen stall in motor_controller.c (~2 s) is what actually trips.
 *   - 500 mA stall -> false-trips during normal moves.
 * Conclusion: the angle-frozen stall is the primary protection; these current
 * limits act as a coarse overcurrent backstop only. Kept at the spec values. */
#define OVERCURRENT_LIMIT_MA 1000U
#define OVERCURRENT_TRIP_MS 200U
#define STALL_CURRENT_LIMIT_MA 800U
#define STALL_CURRENT_TRIP_MS 500U

#define SUB_MODE_SPEED 0U
#define SUB_MODE_POSITION 1U
#define SUB_MODE_TIMED 2U

#endif /* APP_CONFIG_H */
