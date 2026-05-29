#include "indicator.h"
#include "hal_led.h"

/** @brief LED 剩余点亮 tick 数；每次 indicator_tick 调用递减一次。 */
static uint8_t blink_timer = 0;

/**
 * @brief 设置状态指示灯颜色和持续时间。
 *
 * @param r 红色亮度，范围 0 到 255。
 * @param g 绿色亮度，范围 0 到 255。
 * @param b 蓝色亮度，范围 0 到 255。
 * @param duration_ticks 保持点亮的 tick 数，每调用一次 indicator_tick 消耗 1 个 tick。
 * @return 无。
 */
void indicator_set(uint8_t r, uint8_t g, uint8_t b, uint8_t duration_ticks)
{
    hal_led_set_color(r, g, b);
    blink_timer = duration_ticks;
}

/**
 * @brief 更新指示灯计时状态，到期后自动熄灭 LED。
 *
 * @param 无。
 * @return 无。
 */
void indicator_tick(void)
{
    if (blink_timer > 0) {
        blink_timer--;
        if (blink_timer == 0)
            hal_led_clear();
    }
}
