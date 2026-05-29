#include "hal_led.h"
#include "board_config.h"
#include "led_strip.h"
#include "esp_err.h"

/** @brief RGB LED 灯带驱动句柄，当前工程只使用 1 颗可寻址 LED。 */
static led_strip_handle_t strip;

/**
 * @brief 初始化 RGB LED 驱动。
 *
 * @param 无。
 * @return 无。
 */
void hal_led_init(void)
{
    /** LED 灯带基础配置，指定 GPIO 和 LED 数量。 */
    led_strip_config_t strip_cfg = {
        .strip_gpio_num = LED_PIN,
        .max_leds       = 1
    };

    /** RMT 后端配置，指定 LED 信号输出分辨率及是否使用 DMA。 */
    led_strip_rmt_config_t rmt_cfg = {
        .resolution_hz    = 10 * 1000 * 1000,
        .flags.with_dma   = false
    };
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &strip));
    led_strip_clear(strip);
}

/**
 * @brief 设置 RGB LED 颜色。
 *
 * @param r 红色亮度，范围 0 到 255。
 * @param g 绿色亮度，范围 0 到 255。
 * @param b 蓝色亮度，范围 0 到 255。
 * @return 无。
 */
void hal_led_set_color(uint8_t r, uint8_t g, uint8_t b)
{
    led_strip_set_pixel(strip, 0, r, g, b);
    led_strip_refresh(strip);
}

/**
 * @brief 熄灭 RGB LED。
 *
 * @param 无。
 * @return 无。
 */
void hal_led_clear(void)
{
    led_strip_clear(strip);
}
