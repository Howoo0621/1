#pragma once

/*
 * 电机驱动硬件抽象层接口。
 * 封装 PWM H 桥驱动细节，为上层提供方向和速度统一控制。
 */

/**
 * @brief 初始化电机驱动外设。
 *
 * @param 无。
 * @return 无。
 */
void hal_motor_init(void);

/**
 * @brief 设置电机输出速度和方向。
 *
 * @param speed 电机速度命令，范围 -10000 到 +10000；负数反转，正数正转，0 停止。
 * @return 无。
 */
void hal_motor_set_speed(int speed);
