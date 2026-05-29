#pragma once

/*
 * 应用层配置参数。
 * 这些参数描述控制算法、协议约束和默认运行参数，原则上不依赖具体硬件平台。
 */

/** @brief 传感器最大角度范围，单位度 - MT6701 全量程 360 度。 */
#define SENSOR_ANGLE_AT_MAX     360.0f

/** @brief 自标定后机械角度最小值，单位度。 */
#define ANGLE_CALIB_MIN_DEG     0.0f

/** @brief 自标定后机械角度最大值，单位度。 */
#define ANGLE_CALIB_MAX_DEG     75.0f

/** @brief 反转端（小角度侧）距机械极限的留白，单位度；标定仍可使用全行程。 */
#define ANGLE_LIMIT_MARGIN_REV_DEG  1.5f

/** @brief 正转端（大角度侧）距机械极限的留白，单位度；标定仍可使用全行程。 */
#define ANGLE_LIMIT_MARGIN_FWD_DEG  3.5f

/** @brief 正常运行允许的最小角度，单位度。 */
#define ANGLE_OP_MIN_DEG        (ANGLE_CALIB_MIN_DEG + ANGLE_LIMIT_MARGIN_REV_DEG)

/** @brief 正常运行允许的最大角度，单位度。 */
#define ANGLE_OP_MAX_DEG        (ANGLE_CALIB_MAX_DEG - ANGLE_LIMIT_MARGIN_FWD_DEG)

/** @brief 自标定时正转极限位置映射到的角度，单位度。 */
#define ANGLE_CALIB_FORWARD_LIMIT_DEG  ANGLE_CALIB_MAX_DEG

/** @brief 自标定时反转极限位置映射到的角度，单位度。 */
#define ANGLE_CALIB_REVERSE_LIMIT_DEG  ANGLE_CALIB_MIN_DEG

/** @brief 自标定开环 PWM，正数正转、负数反转。 */
#define ANGLE_CALIB_PWM         4800

/** @brief 自标定堵转检测连续周期数。 */
#define ANGLE_CALIB_STALL_CYCLES  50

/** @brief 自标定堵转判断角度变化阈值，单位度/周期。 */
#define ANGLE_CALIB_STALL_DELTA_DEG  0.02f

/** @brief 自标定单向运动最大时间，单位毫秒。 */
#define ANGLE_CALIB_TIMEOUT_MS  15000

/** @brief 自标定开始后忽略堵转检测的启动时间，单位毫秒。 */
#define ANGLE_CALIB_SETTLE_MS   500

/** @brief 自标定两端原始角度最小跨度，过小表示标定无效。 */
#define ANGLE_CALIB_MIN_RAW_SPAN  5.0f

/** @brief PD 位置控制器比例系数，误差越大输出 PWM 越大。 */
#define MOTOR_KP                500.0f

/** @brief PD 位置控制器微分系数，用于抑制速度过快和减小超调。 */
#define MOTOR_KD                50.0f

/** @brief 梯形速度规划最大速度，单位度/秒。 */
#define TRAJ_MAX_VEL_DPS        120.0f

/** @brief 梯形速度规划最大加速度，单位度/秒^2。 */
#define TRAJ_MAX_ACCEL_DPS2     360.0f

/** @brief 速度前馈增益，单位 PWM/(度/秒)。 */
#define TRAJ_VEL_FF_GAIN        8.0f

/** @brief 目标角度允许误差（外圈），单位度；最终停在该范围内即视为成功，可略大于实际停车精度。 */
#define MOTOR_ALLOW_ERROR       1.5f

/** @brief 到位停车死区（内圈），单位度；轨迹与停机判定用该值，避免在外圈边界提前停下。须小于 MOTOR_ALLOW_ERROR。 */
#define MOTOR_ARRIVE_DEADBAND   0.3f

/** @brief 默认最大运动速度，使用抽象 PWM 标度，范围 0 到 MOTOR_MAX_PWM。 */
#define MOTOR_DEFAULT_MAX_SPEED 8000

/** @brief 电机驱动最大 PWM 抽象值；正数正转，负数反转。 */
#define MOTOR_MAX_PWM           10000

/** @brief 主控制循环周期，单位毫秒。 */
#define CONTROL_LOOP_MS         10

/** @brief 默认运动超时时间，单位秒，超过该时间仍未到位则触发保护。 */
#define DEFAULT_TIMEOUT_S       6

/** @brief 默认状态上报间隔，单位秒。 */
#define DEFAULT_REPORT_S        1

/** @brief 堵转检测连续计数阈值；每次计数对应一个 CONTROL_LOOP_MS 周期。 */
#define STALL_DETECT_CYCLES     200

/** @brief 堵转判断微分阈值；角度变化小于该值且未到位时认为可能堵转。 */
#define STALL_DERIV_THRESHOLD   0.2f

/** @brief 启动阶段堵转检测连续计数阈值（更宽松）。 */
#define STALL_DETECT_CYCLES_STARTUP  300

/** @brief 启动阶段堵转判断微分阈值（更宽松）。 */
#define STALL_DERIV_THRESHOLD_STARTUP  0.1f

/** @brief 到位判断微分阈值；角度变化小于该值时认为电机基本静止。 */
#define ARRIVE_DERIV_THRESHOLD  0.1f

/** @brief 默认相邻电机高度值差限制，单位 0~254 高度值，用于防止机构姿态突变。 */
#define DEFAULT_MAX_DIFF        20.0f

/** @brief 默认多电机异步下发延迟，单位毫秒，用于错开节点动作。 */
#define DEFAULT_ASYNC_DELAY     50

/** @brief 默认相邻电机启动间隔时间，单位毫秒，用于降低电流峰值。 */
#define DEFAULT_MOTOR_START_DELAY  800

/** @brief 默认最小有效 PWM；用于克服电机静摩擦和驱动死区。 */
#define DEFAULT_MIN_PWM         3500

/** @brief 启动阶段初始 PWM 值，用于平滑启动。 */
#define STARTUP_INITIAL_PWM     2500

/** @brief 启动阶段持续时间，单位毫秒。 */
#define STARTUP_PHASE_MS        300

/** @brief 启动阶段 PWM 每个控制周期的增量。 */
#define STARTUP_PWM_STEP        200

/** @brief 启动成功判断阈值，角度变化超过该值认为启动成功。 */
#define STARTUP_SUCCESS_THRESHOLD  0.5f

/** @brief 上位机角度命令允许的最小值，单位度（含极限留白，内部使用）。 */
#define ANGLE_CMD_MIN           ANGLE_OP_MIN_DEG

/** @brief 上位机角度命令允许的最大值，单位度（含极限留白，内部使用）。 */
#define ANGLE_CMD_MAX           ANGLE_OP_MAX_DEG

/** @brief 系统中参与联动控制的电机总数量。 */
#define MOTOR_TOTAL_COUNT       6

/** @brief CAN 配置帧扩展命令：触发目标节点重新执行角度标定。 */
#define CAN_CONFIG_CMD_CALIBRATE  0xA5

/** @brief CAN 事件帧扩展命令：节点上报角度标定结果。 */
#define CAN_EVENT_CMD_CALIBRATION_RESULT  0xA6

/** @brief CAN 事件帧扩展命令：节点上报标定过程某一方向到限。 */
#define CAN_EVENT_CMD_CALIBRATION_LIMIT   0xA7
