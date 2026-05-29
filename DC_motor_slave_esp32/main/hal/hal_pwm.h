/**
 * @file hal_pwm.h
 * @brief PWM 驱动硬件抽象层接口
 *
 * 提供双通道 PWM 控制的统一接口，用于驱动直流电机（H桥控制方式）。
 * 不同硬件平台需在各自的实现文件中完成具体初始化和驱动逻辑。
 */

#ifndef HAL_PWM_H
#define HAL_PWM_H

#include <stdint.h>

/**
 * @brief 初始化 PWM 硬件
 *
 * 配置双通道 PWM 输出引脚、定时器频率、分辨率等参数。
 * 初始化完成后电机应处于停止状态（双路输出低电平）。
 *
 * @param pin_a  电机驱动 A 通道的 GPIO 引脚号
 * @param pin_b  电机驱动 B 通道的 GPIO 引脚号
 * @return  0 成功, 负值表示失败
 */
int hal_pwm_init(int pin_a, int pin_b);

/**
 * @brief 设置电机 PWM 输出
 *
 * 控制电机转速和方向：
 *   - speed > 0: 正转，A 通道输出 PWM，B 通道低电平
 *   - speed < 0: 反转，B 通道输出 PWM，A 通道低电平
 *   - speed = 0: 停止，双通道强制低电平
 *
 * @param speed  速度值，范围 [-10000, +10000]，绝对值越大占空比越高
 */
void hal_pwm_set_speed(int speed);

#endif /* HAL_PWM_H */
