/**
 * @file app_config.h
 * @brief 全局应用配置参数
 *
 * 集中定义与硬件引脚、电机参数、控制算法相关的所有可调宏。
 * 移植到新平台时只需修改此文件中的引脚和传感器参数。
 *
 * 电机 ID 通过编译参数 -DMOTOR_ID=x 指定（2~6），
 * 引脚映射在本文件中自动查表完成，无需手动修改代码。
 * 编译示例: idf.py build -DMOTOR_ID=3
 */

#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include "esp_adc/adc_oneshot.h"

/* =========================================================================
 *  节点标识与引脚映射（按 MOTOR_ID 编译参数自动配置）
 *
 *  映射表：
 *    MOTOR_ID  |  CAN ID  |  PIN_A  |  PIN_B
 *    ----------+----------+---------+--------
 *       2      |  0x02    |   15    |   16
 *       3      |  0x03    |   15    |   16
 *       4      |  0x04    |   16    |   15
 *       5      |  0x05    |   15    |   16
 *       6      |  0x06    |   15    |   16
 * ========================================================================= */

#ifndef MOTOR_ID
    #error "MOTOR_ID not defined! Build with: idf.py build -DMOTOR_ID=<2~6>"
#endif

#if MOTOR_ID == 2
    #define MY_MOTOR_ID    0x02
    #define MOTOR_PIN_A    16
    #define MOTOR_PIN_B    15
#elif MOTOR_ID == 3
    #define MY_MOTOR_ID    0x03
    #define MOTOR_PIN_A    16
    #define MOTOR_PIN_B    15
#elif MOTOR_ID == 4
    #define MY_MOTOR_ID    0x04
    #define MOTOR_PIN_A    16
    #define MOTOR_PIN_B    15
#elif MOTOR_ID == 5
    #define MY_MOTOR_ID    0x05
    #define MOTOR_PIN_A    16
    #define MOTOR_PIN_B    15
#elif MOTOR_ID == 6
    #define MY_MOTOR_ID    0x06
    #define MOTOR_PIN_A    16
    #define MOTOR_PIN_B    15
#else
    #error "Invalid MOTOR_ID! Supported range: 2~6"
#endif

/* =========================================================================
 *  引脚定义 (与 MOTOR_ID 无关的通用引脚)
 * ========================================================================= */

/** @brief CAN 总线发送引脚 */
#define CAN_TX_PIN           5

/** @brief CAN 总线接收引脚 */
#define CAN_RX_PIN           4

/** @brief 状态指示灯 GPIO (ESP32-S3 板载 WS2812) */
#define LED_STATUS_PIN       48

/* =========================================================================
 *  MT6701 磁编码器 I2C 配置
 * ========================================================================= */

/** @brief MT6701 I2C 端口号 */
#define MT6701_I2C_PORT      I2C_NUM_0

/** @brief MT6701 I2C SDA 引脚 */
#define MT6701_SDA_PIN       17

/** @brief MT6701 I2C SCL 引脚 */
#define MT6701_SCL_PIN       18

/** @brief MT6701 I2C 7位地址 */
#define MT6701_I2C_ADDR      0x06

/** @brief MT6701 角度寄存器地址 */
#define MT6701_ANGLE_REG     0x03

/** @brief MT6701 I2C 时钟频率 (Hz) */
#define MT6701_I2C_FREQ_HZ   400000

/** @brief MT6701 I2C 读取超时时间 (ms) */
#define MT6701_I2C_TIMEOUT_MS  50

/** @brief 传感器连续读取失败阈值（超过此值上报错误） */
#define SENSOR_ERROR_THRESHOLD  3

/* =========================================================================
 *  角度传感器参数
 * ========================================================================= */

/** @brief 传感器最大角度范围 (度) - MT6701 全量程 */
#define SENSOR_ANGLE_MAX     360.0f

/** @brief 自标定后机械角度最小值，单位度。 */
#define ANGLE_CALIB_MIN_DEG  0.0f

/** @brief 自标定后机械角度最大值，单位度。 */
#define ANGLE_CALIB_MAX_DEG  75.0f

/** @brief 反转端（小角度侧）距机械极限的留白，单位度；标定仍可使用全行程。 */
#define ANGLE_LIMIT_MARGIN_REV_DEG  1.5f

/** @brief 正转端（大角度侧）距机械极限的留白，单位度；标定仍可使用全行程。 */
#define ANGLE_LIMIT_MARGIN_FWD_DEG  3.5f

/** @brief 正常运行允许的最小角度，单位度。 */
#define ANGLE_OP_MIN_DEG     (ANGLE_CALIB_MIN_DEG + ANGLE_LIMIT_MARGIN_REV_DEG)

/** @brief 正常运行允许的最大角度，单位度。 */
#define ANGLE_OP_MAX_DEG     (ANGLE_CALIB_MAX_DEG - ANGLE_LIMIT_MARGIN_FWD_DEG)

/** @brief 上位机/总线目标角度允许的最小值，单位度。 */
#define ANGLE_CMD_MIN        ANGLE_OP_MIN_DEG

/** @brief 上位机/总线目标角度允许的最大值，单位度。 */
#define ANGLE_CMD_MAX        ANGLE_OP_MAX_DEG

/* =========================================================================
 *  上位机高度协议（与主机 DC_motor_master 一致）
 *  多电机命令 ts,h1..h6 中的 hi 为 0~254 高度值；-1 表示忽略。
 *  相邻电机最大高度差 (max_diff) 仅在主机 gateway 中校验，从机单轴不实施。
 * ========================================================================= */

/** @brief 上位机高度命令最小 8bit 值。 */
#define HEIGHT_CMD_MIN       0

/** @brief 上位机高度命令最大 8bit 值。 */
#define HEIGHT_CMD_MAX       254

/** @brief 默认相邻电机最大高度差（仅主机多电机命令使用，单位高度值）。 */
#define DEFAULT_MAX_HEIGHT_DIFF  20

/** @brief 自标定时正转极限位置映射到的角度，单位度。 */
#define ANGLE_CALIB_FORWARD_LIMIT_DEG  ANGLE_CALIB_MAX_DEG

/** @brief 自标定时反转极限位置映射到的角度，单位度。 */
#define ANGLE_CALIB_REVERSE_LIMIT_DEG  ANGLE_CALIB_MIN_DEG

/** @brief 自标定开环 PWM，正数正转、负数反转。 */
#define ANGLE_CALIB_PWM      4800

/** @brief 自标定堵转检测连续周期数。 */
#define ANGLE_CALIB_STALL_CYCLES  50

/** @brief 自标定堵转判断角度变化阈值，单位度/周期。 */
#define ANGLE_CALIB_STALL_DELTA_DEG  0.02f

/** @brief 自标定单向运动最大时间，单位毫秒。 */
#define ANGLE_CALIB_TIMEOUT_MS  15000

/** @brief 自标定开始后忽略堵转检测的启动时间，单位毫秒。 */
#define ANGLE_CALIB_SETTLE_MS  500

/** @brief 自标定两端原始角度最小跨度，过小表示标定无效。 */
#define ANGLE_CALIB_MIN_RAW_SPAN  5.0f

/* =========================================================================
 *  控制算法参数
 * ========================================================================= */

/** @brief 位置到位容差（外圈），单位度；最终停在该范围内即视为成功。 */
#define POSITION_TOLERANCE   1.5f

/** @brief 到位停车死区（内圈），单位度；轨迹与停机判定用该值。须小于 POSITION_TOLERANCE。 */
#define POSITION_ARRIVE_DEADBAND   0.3f

/** @brief 控制循环周期 (ms) */
#define CONTROL_LOOP_MS      10

/** @brief PD 控制器比例系数 */
#define PD_KP_DEFAULT        500.0f

/** @brief PD 控制器微分系数 */
#define PD_KD_DEFAULT        50.0f

/** @brief 梯形速度规划最大速度 (度/秒) */
#define TRAJ_MAX_VEL_DPS     120.0f

/** @brief 梯形速度规划最大加速度 (度/秒^2) */
#define TRAJ_MAX_ACCEL_DPS2  360.0f

/** @brief 速度前馈增益 (PWM/度每秒) */
#define TRAJ_VEL_FF_GAIN     8.0f

/* =========================================================================
 *  保护参数默认值
 * ========================================================================= */

/** @brief 默认死区补偿最小 PWM 值 */
#define DEFAULT_MIN_PWM      3500

/** @brief 启动阶段初始 PWM 值（更温和的启动） */
#define STARTUP_INITIAL_PWM  2500

/** @brief 启动阶段持续时间 (ms) */
#define STARTUP_PHASE_MS     300

/** @brief 启动阶段 PWM 增量步进 */
#define STARTUP_PWM_STEP     200

/** @brief 默认最大允许运动超时时间 (ms) */
#define DEFAULT_TIMEOUT_MS   6000

/** @brief 默认反馈上报间隔 (ms) */
#define DEFAULT_REPORT_MS    1000

/** @brief 堵转判定连续周期数 (×CONTROL_LOOP_MS = 实际时间) */
#define STALL_DETECT_CYCLES  200

/** @brief 启动阶段堵转判定周期数（更宽松） */
#define STALL_DETECT_CYCLES_STARTUP  300

/** @brief 堵转判定角速度阈值 (度/周期) */
#define STALL_SPEED_THRESH   0.2f

/** @brief 启动阶段堵转判定角速度阈值（更宽松） */
#define STALL_SPEED_THRESH_STARTUP   0.1f

/** @brief 到位判定角速度阈值 (度/周期) */
#define ARRIVE_SPEED_THRESH  0.1f

/** @brief PWM 速度值的绝对最大值 */
#define PWM_SPEED_LIMIT      10000

/* =========================================================================
 *  指示灯参数
 * ========================================================================= */

/** @brief 收到 CAN 指令后 LED 亮起的持续时间 (×CONTROL_LOOP_MS) */
#define LED_BLINK_DURATION   5

/** @brief CAN 配置帧扩展命令：触发目标节点重新执行角度标定。 */
#define CAN_CONFIG_CMD_CALIBRATE  0xA5

/** @brief CAN 事件帧扩展命令：节点上报角度标定结果。 */
#define CAN_EVENT_CMD_CALIBRATION_RESULT  0xA6

/** @brief CAN 事件帧扩展命令：节点上报标定过程某一方向到限。 */
#define CAN_EVENT_CMD_CALIBRATION_LIMIT   0xA7

#endif /* APP_CONFIG_H */
