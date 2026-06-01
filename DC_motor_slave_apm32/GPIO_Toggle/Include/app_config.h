#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <stdint.h>

#define MY_MOTOR_ID 1U
#define CONTROL_LOOP_MS 10U
#define STATUS_REPORT_MS 100U
#define HEALTH_REPORT_MS 1000U
#define LED_HEARTBEAT_MS 500U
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

/* Hardware mapping from the spec */
#define MOTOR_EN_PIN_GPIOB 1U /* PB1 */
#define MOTOR_PH_PIN_GPIOB 0U /* PB0 */
#define MOTOR_NSLEEP_PIN_GPIOA 7U /* PA7 */
#define MOTOR_NFAULT_PIN_GPIOA 6U /* PA6 */
#define MOTOR_IPROPI_ADC_CHANNEL 0U /* PA0 / ADC0 */
#define STATUS_LED_PIN_GPIOB 2U /* PB2 */
#define CAN_TX_PIN_GPIOA 12U /* PA12 */
#define CAN_RX_PIN_GPIOA 11U /* PA11 */
#define I2C_SDA_PIN_GPIOB 10U /* PB10 */
#define I2C_SCL_PIN_GPIOB 11U /* PB11 */

#endif /* APP_CONFIG_H */
