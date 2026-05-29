#pragma once

#include <stdint.h>

/*
 * LED 指示灯硬件抽象层接口。
 * 封装可寻址 RGB LED 控制，供应用层显示运行、通信和错误状态。
 */

/**
 * @brief 初始化 RGB LED 驱动。
 *
 * @param 无。
 * @return 无。
 */
void hal_led_init(void);

/**
 * @brief 设置 RGB LED 颜色。
 *
 * @param r 红色亮度，范围 0 到 255。
 * @param g 绿色亮度，范围 0 到 255。
 * @param b 蓝色亮度，范围 0 到 255。
 * @return 无。
 */
void hal_led_set_color(uint8_t r, uint8_t g, uint8_t b);

/**
 * @brief 熄灭 RGB LED。
 *
 * @param 无。
 * @return 无。
 */
void hal_led_clear(void);
