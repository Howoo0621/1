/**
 * @file hal_adc.h
 * @brief ADC 驱动硬件抽象层接口
 *
 * 提供模拟量采集的统一接口，用于读取角度传感器（电位器）电压值。
 * 不同硬件平台需在各自的实现文件中完成 ADC 初始化和校准逻辑。
 */

#ifndef HAL_ADC_H
#define HAL_ADC_H

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief 初始化 ADC 硬件
 *
 * 配置 ADC 通道、采样位宽、衰减等参数，并完成校准。
 *
 * @return  0 成功, 负值表示失败
 */
int hal_adc_init(void);

/**
 * @brief 读取 ADC 电压值
 *
 * 对预配置的 ADC 通道进行一次采样，并通过校准将原始值转换为电压值（毫伏）。
 *
 * @return  电压值，单位 mV；读取失败时返回 0
 */
int hal_adc_read_mv(void);

/**
 * @brief 判断最近一次 ADC 读取是否有效
 *
 * 用于控制层区分真实 0 mV 与 ADC 读取/校准失败。
 *
 * @return  true 表示最近一次读取成功，false 表示读取或校准失败
 */
bool hal_adc_last_read_ok(void);

#endif /* HAL_ADC_H */
