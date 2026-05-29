#pragma once

#include <stdint.h>

/*
 * 运行时配置管理模块。
 * 管理需要跨重启保存的系统参数，并为控制、网关等模块提供统一访问入口。
 */

/**
 * @brief 系统运行配置结构体。
 */
typedef struct {
    /** @brief 相邻电机最大允许高度差，单位 0~254 高度值（非角度）。 */
    float max_diff;

    /** @brief 多节点命令下发间隔，单位毫秒。 */
    int   async_delay;

    /** @brief 最小有效 PWM，用于电机死区补偿。 */
    int   min_pwm;

    /** @brief 单次运动超时时间，单位秒。 */
    int   timeout_s;

    /** @brief 周期状态上报间隔，单位秒。 */
    int   report_s;

    /** @brief 相邻电机启动间隔时间，单位毫秒。 */
    int   motor_start_delay;
} system_config_t;

/**
 * @brief 初始化配置管理器，从持久化存储加载配置，缺省项使用默认值。
 *
 * @param 无。
 * @return 无。
 */
void config_mgr_init(void);

/**
 * @brief 保存当前运行配置到持久化存储。
 *
 * @param 无。
 * @return 无。
 */
void config_mgr_save(void);

/**
 * @brief 获取当前运行配置对象。
 *
 * @param 无。
 * @return system_config_t* 配置结构体指针，调用者可读取或修改其中字段。
 */
system_config_t *config_mgr_get(void);
