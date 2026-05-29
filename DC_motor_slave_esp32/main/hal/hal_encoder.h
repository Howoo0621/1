/**
 * @file hal_encoder.h
 * @brief 磁编码器驱动硬件抽象层接口
 *
 * 提供磁编码器角度采集的统一接口，用于读取电机角度传感器数据。
 * 不同硬件平台需在各自的实现文件中完成 I2C 初始化和 MT6701 通信逻辑。
 */

#ifndef HAL_ENCODER_H
#define HAL_ENCODER_H

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief 初始化磁编码器硬件
 *
 * 配置 I2C 总线、初始化 MT6701 磁编码器通信。
 *
 * @return  0 成功, 负值表示失败
 */
int hal_encoder_init(void);

/**
 * @brief 读取编码器标定后角度值
 *
 * @param angle  指向角度输出变量的指针，单位：度，范围由角度映射标定值决定
 * @return  0 成功, 负值表示读取失败
 */
int hal_encoder_read_angle(float *angle);

/**
 * @brief 读取 MT6701 原始物理角度
 *
 * @param angle  指向角度输出变量的指针，单位：度，范围 [0.0, 360.0)
 * @return  0 成功, 负值表示读取失败
 */
int hal_encoder_read_raw_angle(float *angle);

/**
 * @brief 设置角度线性映射关系
 *
 * @param raw_at_min 标定最小角度对应的原始读数
 * @param raw_at_max 标定最大角度对应的原始读数
 * @param mapped_min 标定后的最小角度
 * @param mapped_max 标定后的最大角度
 * @return true 表示映射有效并已启用，false 表示边界过近无法启用
 */
bool hal_encoder_set_angle_map(float raw_at_min, float raw_at_max,
                               float mapped_min, float mapped_max);

/**
 * @brief 关闭角度映射，读取值恢复为 MT6701 原始物理角度
 */
void hal_encoder_clear_angle_map(void);

/**
 * @brief 判断角度映射是否已经启用
 *
 * @return true 表示已启用角度映射
 */
bool hal_encoder_angle_map_is_valid(void);

/**
 * @brief 判断最近一次编码器读取是否有效
 *
 * 用于控制层区分真实角度值与 I2C 读取失败。
 *
 * @return  true 表示最近一次读取成功，false 表示读取失败
 */
bool hal_encoder_last_read_ok(void);

/**
 * @brief 获取连续读取失败次数
 *
 * 用于故障诊断和错误上报判断。
 *
 * @return  连续失败次数
 */
uint8_t hal_encoder_get_error_count(void);

/**
 * @brief 重置连续读取失败计数器
 *
 * 在成功读取或故障处理后调用。
 */
void hal_encoder_reset_error_count(void);

/**
 * @brief 获取最近一次成功读取的 MT6701 14 位原始计数值（0~16383）。
 */
uint16_t hal_encoder_get_last_raw_count(void);

#endif /* HAL_ENCODER_H */
