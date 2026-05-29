#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * 角度传感器硬件抽象层接口。
 * 通过 I2C 读取 MT6701 磁编码器角度数据，并转换为机械角度。
 */

/**
 * @brief 初始化角度传感器（MT6701 磁编码器）。
 *
 * @param 无。
 * @return 无。
 */
void hal_sensor_init(void);

/**
 * @brief 读取当前标定后角度。
 *
 * @param 无。
 * @return float 当前角度，单位度，范围由角度映射标定值决定。
 */
float hal_sensor_read_angle(void);

/**
 * @brief 读取 MT6701 原始物理角度。
 *
 * @param angle 指向角度输出变量的指针，单位度，范围 [0.0, 360.0)。
 * @return true 表示读取成功，false 表示读取失败。
 */
bool hal_sensor_read_raw_angle(float *angle);

/**
 * @brief 设置角度线性映射关系。
 *
 * @param raw_at_min 标定最小角度对应的原始读数。
 * @param raw_at_max 标定最大角度对应的原始读数。
 * @param mapped_min 标定后的最小角度。
 * @param mapped_max 标定后的最大角度。
 * @return true 表示映射有效并已启用，false 表示边界过近无法启用。
 */
bool hal_sensor_set_angle_map(float raw_at_min, float raw_at_max,
                              float mapped_min, float mapped_max);

/**
 * @brief 关闭角度映射，读取值恢复为 MT6701 原始物理角度。
 */
void hal_sensor_clear_angle_map(void);

/**
 * @brief 判断角度映射是否已经启用。
 *
 * @return true 表示已启用角度映射。
 */
bool hal_sensor_angle_map_is_valid(void);

/**
 * @brief 判断最近一次角度采样是否有效。
 *
 * 用于上层区分真实角度值与 I2C 读取失败。
 *
 * @return true 表示最近一次采样成功，false 表示读取失败。
 */
bool hal_sensor_last_read_ok(void);

/**
 * @brief 获取连续读取失败次数。
 *
 * 用于故障诊断和错误上报判断。
 *
 * @return 连续失败次数。
 */
uint8_t hal_sensor_get_error_count(void);

/**
 * @brief 重置连续读取失败计数器。
 *
 * 在成功读取或故障处理后调用。
 */
void hal_sensor_reset_error_count(void);

/**
 * @brief 获取最近一次成功读取的 MT6701 14 位原始计数值（0~16383）。
 */
uint16_t hal_sensor_get_last_raw_count(void);
