#include "hal_strip.h"
#include "board_config.h"
#include "led_strip.h"
#include "esp_err.h"
#include "esp_log.h"

static const char *TAG = "HAL_STRIP";

/** @brief Driver handles for the two external strips. */
static led_strip_handle_t s_strip[HAL_STRIP_COUNT];

/** @brief Mapping table from strip index to data-pin GPIO. */
static const int s_strip_gpio[HAL_STRIP_COUNT] = {
    STRIP1_PIN,
    STRIP2_PIN,
};

/** @brief Number of LEDs on each strip. */
static const uint16_t s_strip_led_count[HAL_STRIP_COUNT] = {
    STRIP1_LED_COUNT,
    STRIP2_LED_COUNT,
};

/**
 * @brief Initialize all external WS2812 strips (RMT backend).
 *
 * Each strip uses 1 RMT TX channel; the ESP32-C3 has 2 RMT TX channels total,
 * exactly enough for both strips.
 *
 * @param None.
 * @return None.
 */
void hal_strip_init(void)
{
    for (int i = 0; i < HAL_STRIP_COUNT; i++) {
        /** Basic strip configuration: GPIO, LED count, WS2812 color order. */
        led_strip_config_t strip_cfg = {
            .strip_gpio_num = s_strip_gpio[i],
            .max_leds       = s_strip_led_count[i],
            .led_model      = LED_MODEL_WS2812,
            .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
        };

        /** RMT backend configuration: 10 MHz resolution, no DMA.
         *  mem_block_symbols must be 48 (= SOC_RMT_MEM_WORDS_PER_CHANNEL on the
         *  ESP32-C3) so each strip's TX channel consumes exactly one memory
         *  block. A larger value (e.g. 64) forces the first channel to borrow a
         *  second block, leaving no free TX channel for the second strip and
         *  aborting hal_strip_init() with ESP_ERR_NOT_FOUND ("no free tx channels"). */
        led_strip_rmt_config_t rmt_cfg = {
            .clk_src        = RMT_CLK_SRC_DEFAULT,
            .resolution_hz  = 10 * 1000 * 1000,
            .mem_block_symbols = 48,
            .flags.with_dma = false,
        };
        esp_err_t err = led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &s_strip[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "strip %d init failed: %s (strip disabled)", i, esp_err_to_name(err));
            s_strip[i] = NULL;
            continue;
        }
        led_strip_clear(s_strip[i]);
    }
}

/**
 * @brief Return the number of LEDs per strip.
 *
 * @return Number of WS2812 LEDs per strip.
 */
uint16_t hal_strip_led_count(uint8_t strip)
{
    if (strip >= HAL_STRIP_COUNT) {
        return 0;
    }
    return s_strip_led_count[strip];
}

/**
 * @brief Set the color of a single LED on the specified strip (writes to cache only).
 */
void hal_strip_set_pixel(uint8_t strip, uint16_t led, uint8_t r, uint8_t g, uint8_t b)
{
    if (strip >= HAL_STRIP_COUNT || led >= s_strip_led_count[strip] || s_strip[strip] == NULL) {
        return;
    }
    led_strip_set_pixel(s_strip[strip], led, r, g, b);
}

/**
 * @brief Fill an entire strip with a single color (writes to cache only).
 */
void hal_strip_fill(uint8_t strip, uint8_t r, uint8_t g, uint8_t b)
{
    if (strip >= HAL_STRIP_COUNT || s_strip[strip] == NULL) {
        return;
    }
    for (uint16_t i = 0; i < s_strip_led_count[strip]; i++) {
        led_strip_set_pixel(s_strip[strip], i, r, g, b);
    }
}

/**
 * @brief Output the strip cache contents to the hardware.
 */
void hal_strip_refresh(uint8_t strip)
{
    if (strip >= HAL_STRIP_COUNT || s_strip[strip] == NULL) {
        return;
    }
    led_strip_refresh(s_strip[strip]);
}

/**
 * @brief Turn off all LEDs on the specified strip and apply immediately.
 */
void hal_strip_clear(uint8_t strip)
{
    if (strip >= HAL_STRIP_COUNT || s_strip[strip] == NULL) {
        return;
    }
    led_strip_clear(s_strip[strip]);
}
