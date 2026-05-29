/**
 * @file hal_led_esp32.c
 * @brief ESP32 WS2812 (NeoPixel) 指示灯驱动实现
 *
 * 使用 ESP-IDF led_strip 组件通过 RMT 外设驱动 WS2812 RGB LED。
 */

#include "hal/hal_led.h"
#include "led_strip.h"
#include "esp_log.h"

static const char *TAG = "HAL_LED";

static led_strip_handle_t s_led_strip = NULL;

int hal_led_init(int gpio_pin)
{
    led_strip_config_t strip_config = {
        .strip_gpio_num = gpio_pin,
        .max_leds       = 1,
    };
    led_strip_rmt_config_t rmt_config = {
        .clk_src       = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .flags.with_dma = false,
    };

    esp_err_t ret = led_strip_new_rmt_device(&strip_config, &rmt_config, &s_led_strip);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init WS2812 on pin %d", gpio_pin);
        return -1;
    }

    led_strip_clear(s_led_strip);
    ESP_LOGI(TAG, "WS2812 initialized on pin %d", gpio_pin);
    return 0;
}

void hal_led_set_color(uint8_t red, uint8_t green, uint8_t blue)
{
    if (s_led_strip == NULL) return;
    led_strip_set_pixel(s_led_strip, 0, red, green, blue);
    led_strip_refresh(s_led_strip);
}

void hal_led_off(void)
{
    if (s_led_strip == NULL) return;
    led_strip_clear(s_led_strip);
}
