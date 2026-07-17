#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <stdint.h>

/* Fallback / default node id, used by the bootloader before the app has an
 * assigned id. Operationally the id is assigned at runtime by the ESP32 master
 * (see node_id.c / can_service.c); a slave boots UNSET and waits for it. */
#define MY_MOTOR_ID 1U

/* Application firmware version reported over CAN for OTA validation scripts.
 * CMake builds may override these with -DAPM32_APP_VERSION_* values. */
#ifndef APM32_APP_VERSION_MAJOR
#define APM32_APP_VERSION_MAJOR 1U
#endif
#ifndef APM32_APP_VERSION_MINOR
#define APM32_APP_VERSION_MINOR 0U
#endif
#ifndef APM32_APP_VERSION_PATCH
#define APM32_APP_VERSION_PATCH 0U
#endif

/* ---- Master-driven node-id enumeration (slave side) -----------------------
 * The ESP32 master owns the id assignment; each APM32 slave is passive. A slave
 * boots UNSET (no id, ignores motor commands) and waits for the master:
 *   - ENUM_POLL  (master->bus): roll-call. A provisioned slave answers with
 *                ENUM_ACK(id, uid).
 *   - ENUM_OFFER (master->bus, data[0]=id): an UNSET slave may take that id; it
 *                does so tentatively and answers ENUM_ACK(id, uid).
 *   - ENUM_ASSIGN(master->bus, [0]=id [1..4]=target uid): the master relocates a
 *                specific slave (collision resolution). The targeted slave
 *                adopts the new id and re-ACKs.
 * ENUM_ACK carries the board's 32-bit chip UID so the master can tell two
 * boards apart and address one specifically. ACKs are delayed by a small
 * uid-derived backoff so several slaves answering the same frame do not collide
 * on the bus (the master still resolves any residual collision via ASSIGN).
 *
 * This is independent of power-on order, so it is robust to software reboots
 * (e.g. OTA) that bypass the PMOS power-on cascade. */
#define NODE_ID_UNSET 0U
#define NODE_ID_MIN 1U
#define NODE_ID_MAX 6U

/* Spread (ms) for the uid-derived ENUM_ACK backoff: a slave answers a POLL/OFFER
 * after (uid % NODE_ID_ENUM_ACK_SPREAD_MS) ms, so concurrent answers are
 * staggered across the bus rather than colliding. */
#define NODE_ID_ENUM_ACK_SPREAD_MS 48U

/* Enumeration CAN ids — clear of the motor protocol (0x000 cmd, 0x001-0x0NN
 * feedback, 0x100+id events) and the OTA bootloader (0x7DD/0x7DE). */
#define CAN_STD_ID_ENUM_OFFER  0x7E0U   /* master -> bus: data[0]=offered id        */
#define CAN_STD_ID_ENUM_ACK    0x7E1U   /* slave  -> master: [0]=id [1..4]=uid32    */
#define CAN_STD_ID_ENUM_ASSIGN 0x7E2U   /* master -> bus: [0]=id [1..4]=target uid32 */
#define CAN_STD_ID_ENUM_POLL   0x7E3U   /* master -> bus: roll-call (no payload)     */

#define CONTROL_LOOP_MS 10U
#define DEFAULT_REPORT_MS 1000U
#define DEFAULT_TIMEOUT_MS 6000U
#define DEFAULT_MIN_PWM 3500U
#define PWM_SPEED_LIMIT 10000U

#define ANGLE_CALIB_MIN_DEG 0.0f
#define ANGLE_CALIB_MAX_DEG 60.0f
#define ANGLE_LIMIT_MARGIN_REV_DEG 0.0f
#define ANGLE_LIMIT_MARGIN_FWD_DEG 0.0f
#define ANGLE_OP_MIN_DEG (ANGLE_CALIB_MIN_DEG + ANGLE_LIMIT_MARGIN_REV_DEG)
#define ANGLE_OP_MAX_DEG (ANGLE_CALIB_MAX_DEG - ANGLE_LIMIT_MARGIN_FWD_DEG)
#define ANGLE_CMD_MIN ANGLE_OP_MIN_DEG
#define ANGLE_CMD_MAX ANGLE_OP_MAX_DEG

#define CALIBRATION_PWM 3000
#define CALIBRATION_SETTLE_CYCLES 30U
#define CALIBRATION_STABLE_CYCLES 80U
#define CALIBRATION_MAX_CYCLES 1200U
#define CALIBRATION_RAW_STABLE_THRESHOLD 2U

/* KTH5502 zero-only calibration. The installed sensor count decreases as the
 * mechanical angle increases. Endpoint detection starts only after a full
 * downstroke, then requires two quiet 500 ms windows before sampling zero. */
#define KTH5502_RAW_DIRECTION (-1)
#define KTH5502_CALIB_MIN_SEARCH_CYCLES 350U
#define KTH5502_CALIB_CHECK_WINDOW_CYCLES 50U
#define KTH5502_CALIB_NO_PROGRESS_COUNTS 600U
#define KTH5502_CALIB_NO_PROGRESS_WINDOWS 2U
#define KTH5502_CALIB_MAX_SEARCH_CYCLES 600U
#define KTH5502_CALIB_ZERO_SETTLE_CYCLES 15U
#define KTH5502_CALIB_ZERO_SAMPLE_CYCLES 32U

#define POSITION_TOLERANCE 1.5f
#define POSITION_ARRIVE_DEADBAND 0.3f
#define PD_KP_DEFAULT 500.0f
#define PD_KD_DEFAULT 50.0f
#define TRAJ_MAX_VEL_DPS 120.0f
#define TRAJ_MAX_ACCEL_DPS2 360.0f
#define TRAJ_VEL_FF_GAIN 8.0f
#define STARTUP_INITIAL_PWM 2500
#define STARTUP_PHASE_MS 200U
#define STARTUP_PWM_STEP 300
#define STARTUP_KICK_PWM 6000
#define STARTUP_KICK_MS 30U
#define STALL_DETECT_CYCLES 300U
#define STALL_DETECT_CYCLES_STARTUP 450U
#define STALL_SPEED_THRESH 0.2f
#define STALL_SPEED_THRESH_STARTUP 0.1f
/* Minimum net shaft headway (deg) that must accumulate within STALL_DETECT_CYCLES
 * before a stall is declared. The detector tracks PROGRESS, not per-cycle speed,
 * so a slow-but-moving command (e.g. breaking static friction off a calibration
 * end stop) does not false-trip; only a shaft truly frozen against a jam does. */
#define STALL_PROGRESS_DEG 0.5f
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
/* CONFIG ext-cmd/version event used by ESP32-side HIL scripts to verify that
 * every online APM32 actually rebooted into the expected app image. */
#define CAN_CONFIG_CMD_REPORT_VERSION 0xB3U
#define CAN_EVENT_CMD_APP_VERSION 0xA8U
/* CONFIG ext-cmd that reboots the node into the CAN bootloader for a
 * firmware-over-CAN update (sets the BKP magic, then SYSRESETREQ). */
#define CAN_CONFIG_CMD_REBOOT_BOOTLOADER 0xB0U
/* 0xB1 was CAN_CONFIG_CMD_RESET_NODE_ID, which erased the persisted node id.
 * The id is no longer stored in flash (it re-enumerates on every power-on), so
 * the command is obsolete; renumbering the chain just needs a power-cycle. The
 * opcode is left reserved to avoid reuse. */
/* CONFIG ext-cmd that puts the running app into "receive a new bootloader over
 * CAN" mode: the app flashes the 16 KB boot region at 0x08000000 (the
 * bootloader cannot rewrite itself). Pairs with 0xB0 (which updates the app
 * region) to make the entire firmware field-updatable. See bootloader_update.c. */
#define CAN_CONFIG_CMD_UPDATE_BOOTLOADER 0xB2U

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
/* Net shaft headway (CENTI-degrees) the current-based stall must see within
 * STALL_CURRENT_TRIP_MS or it declares a jam. 0.20 deg over 500 ms = a ~0.4 deg/s
 * floor: comfortably above MT6701 jitter (~0.04 deg) so a real jam is caught, yet
 * low enough that any genuine movement clears it (no false stall on slow starts). */
#define STALL_CURRENT_PROGRESS_CENTIDEG 20U
/* Grace window (ms) after every motion command during which the current-based
 * stall detector only re-anchors and never accumulates. A motor restarting from
 * standstill — typically right after a stall fault was cleared by a new command
 * — draws near-stall current while breaking away, and must not be re-tripped by
 * the stale window of the jam it is recovering from. Mirrors the controller's
 * STARTUP_PHASE_MS startup grace; a jam that persists still trips
 * STALL_CURRENT_TRIP_MS after the grace ends (worst case 800 ms post-command). */
#define STALL_RECOVERY_GRACE_MS 300U

#define SUB_MODE_SPEED 0U
#define SUB_MODE_POSITION 1U
#define SUB_MODE_TIMED 2U

#endif /* APP_CONFIG_H */
