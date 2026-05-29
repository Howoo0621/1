/**
 * @file hal_led.h
 * @brief 指示灯驱动硬件抽象层接口
 *
 * 提供状态指示灯的统一控制接口。
 * 支持 WS2812 RGB 灯、普通 GPIO LED 等不同硬件实现。
 */

#ifndef HAL_LED_H
#define HAL_LED_H

#include <stdint.h>

/**
 * @brief 初始化指示灯硬件
 *
 * @param gpio_pin  指示灯控制引脚号
 * @return  0 成功, 负值表示失败
 */
int hal_led_init(int gpio_pin);

/**
 * @brief 设置指示灯颜色
 *
 * @param red    红色分量，0~255
 * @param green  绿色分量，0~255
 * @param blue   蓝色分量，0~255
 */
void hal_led_set_color(uint8_t red, uint8_t green, uint8_t blue);

/**
 * @brief 关闭指示灯
 *
 * 将灯设为全灭状态（RGB 全 0）。
 */
void hal_led_off(void);

#endif /* HAL_LED_H */
