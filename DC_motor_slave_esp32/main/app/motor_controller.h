/**
 * @file motor_controller.h
 * @brief 电机控制器模块接口
 *
 * 实现直流电机的 PD 位置闭环控制、速度控制、
 * 时间约束插补、堵转保护和超时保护等运动控制逻辑。
 * 该模块不直接操作硬件，通过 HAL 接口驱动电机和读取传感器。
 */

#ifndef MOTOR_CONTROLLER_H
#define MOTOR_CONTROLLER_H

#include <stdint.h>
#include <stdbool.h>

/* =========================================================================
 *  电机运行子模式
 * ========================================================================= */

/** @brief 速度模式：直接 PWM 开环控制 */
#define SUB_MODE_SPEED      0

/** @brief 常规位置模式：PD 闭环控制到目标角度 */
#define SUB_MODE_POSITION   1

/** @brief 时间约束位置模式：在指定时间内匀速到达目标角度 */
#define SUB_MODE_TIMED      2

/* =========================================================================
 *  电机状态码
 * ========================================================================= */

/** @brief 待机状态（电机停止，等待指令） */
#define MOTOR_STATUS_IDLE      0

/** @brief 运行中（正在执行运动指令） */
#define MOTOR_STATUS_RUNNING   1

/** @brief 到位（成功到达目标位置） */
#define MOTOR_STATUS_ARRIVED   2

/** @brief 异常（堵转或超时） */
#define MOTOR_STATUS_ERROR     3

/** @brief 无故障 */
#define MOTOR_FAULT_NONE       0

/** @brief 堵转故障 */
#define MOTOR_FAULT_STALL      1

/** @brief 运动超时故障 */
#define MOTOR_FAULT_TIMEOUT    2

/** @brief 角度传感器读取故障 */
#define MOTOR_FAULT_SENSOR     3

/** @brief 传感器错误状态码（用于CAN上报） */
#define MOTOR_STATUS_SENSOR_ERROR  4

/* =========================================================================
 *  电机控制器状态结构体
 * ========================================================================= */

/** @brief 电机控制器的完整运行时状态 */
typedef struct {
    /* 控制参数 */
    float    kp;                 /**< PD 比例系数 */
    float    kd;                 /**< PD 微分系数 */
    float    previous_error;     /**< 上一周期的位置误差 (用于微分项) */

    /* 目标与状态 */
    uint8_t  sub_mode;           /**< 当前子模式: SUB_MODE_SPEED / POSITION / TIMED */
    uint8_t  status_code;        /**< 当前状态码: MOTOR_STATUS_xxx */
    float    target_angle;       /**< 最终目标角度 (度) */
    float    ideal_angle;        /**< 插补虚拟目标角度 (位置/时间模式中使用) */
    int16_t  set_speed;          /**< 目标速度 或 最大限速 [-10000, +10000] */
    int16_t  actual_pwm;         /**< 当前实际输出的 PWM 值 */

    /* 保护机制 */
    uint16_t stall_counter;      /**< 堵转检测连续计数器 */
    uint32_t timeout_counter;    /**< 运动超时累计计数器 (ms) */
    int      min_pwm;            /**< 死区补偿最小 PWM 值 */
    int      timeout_ms;         /**< 最大允许运动时间 (ms) */
    
    /* 启动优化 */
    uint16_t startup_counter;    /**< 启动阶段计数器 (ms) */
    bool     is_startup_phase;   /**< 是否处于启动阶段 */
    float    last_angle;         /**< 上一周期角度（用于检测实际运动） */
    float    profile_angle;      /**< 梯形轨迹规划输出角度 (度) */
    float    profile_velocity;   /**< 梯形轨迹规划输出速度 (度/秒) */
    bool     fault_latched;      /**< 保护故障锁存，需急停或新目标命令清除 */
    uint8_t  fault_reason;       /**< 最近一次故障原因: MOTOR_FAULT_xxx */

    /* 时间约束模式专用 */
    float    start_angle;        /**< 时间约束模式起始角度 (度) */
    uint16_t expected_time_ms;   /**< 期望到达时间 (ms) */
    uint16_t elapsed_time_ms;    /**< 已用时间 (ms) */

    /* 上报控制 */
    int      report_ms;          /**< 反馈上报间隔 (ms) */
} motor_ctrl_t;

/**
 * @brief 初始化电机控制器状态
 *
 * 将控制器各字段设为默认值（PD 参数、保护阈值等）。
 * 不操作硬件，硬件初始化由 HAL 层完成。
 *
 * @param ctrl  指向电机控制器结构体的指针
 */
void motor_ctrl_init(motor_ctrl_t *ctrl);

/**
 * @brief 获取当前角度
 *
 * 通过 HAL ADC 读取电压值，并根据传感器参数映射为物理角度。
 *
 * @return  当前角度值 (度)，范围 [0, SENSOR_ANGLE_MAX]
 */
float motor_ctrl_get_angle(void);

/**
 * @brief 设置电机速度并更新状态记录
 *
 * 通过 HAL PWM 驱动电机，同时更新 ctrl->actual_pwm。
 *
 * @param ctrl   指向电机控制器结构体的指针
 * @param speed  速度值 [-10000, +10000]
 */
void motor_ctrl_set_speed(motor_ctrl_t *ctrl, int speed);

/**
 * @brief 执行一个控制周期的闭环计算
 *
 * 根据当前子模式（位置/时间约束）执行 PD 控制、死区补偿、
 * 堵转检测和超时保护。速度模式下此函数不执行任何操作。
 * 每个控制周期（CONTROL_LOOP_MS）调用一次。
 *
 * @param ctrl       指向电机控制器结构体的指针
 * @param now_angle  当前实际角度 (度)
 * @return  如果状态发生变化（到位/异常）返回 true，否则返回 false
 */
bool motor_ctrl_update(motor_ctrl_t *ctrl, float now_angle);

/**
 * @brief 处理新的运动指令
 *
 * 接收到 CAN 控制帧后调用，更新目标角度、子模式、速度等参数，
 * 并重置保护计数器。
 *
 * @param ctrl         指向电机控制器结构体的指针
 * @param sub_mode     子模式 (0:速度, 1:位置, 2:时间约束)
 * @param angle_deg    目标角度 (度)
 * @param speed_or_time  子模式0/1时为速度值，子模式2时为期望到达时间(ms)
 */
void motor_ctrl_set_target(motor_ctrl_t *ctrl, uint8_t sub_mode,
                           float angle_deg, int16_t speed_or_time);

/**
 * @brief 紧急停止
 *
 * 立即停止电机、清零所有运行状态，回到待机。
 *
 * @param ctrl  指向电机控制器结构体的指针
 */
void motor_ctrl_emergency_stop(motor_ctrl_t *ctrl);

#endif /* MOTOR_CONTROLLER_H */
