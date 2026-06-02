#include "hal_led.h"
#include "board_config.h"
#include "led_strip.h"
#include "esp_err.h"
#include "esp_log.h"

static const char *TAG = "HAL_LED";

/** @brief On-board status LED driver handle; uses only 1 addressable LED. */
static led_strip_handle_t strip;

/**
 * @brief Initialize the on-board status LED driver (SPI backend).
 *
 * The ESP32-C3 has only 2 RMT TX channels, both already allocated to the two
 * external strips (see hal_strip_esp32.c). The on-board status LED therefore
 * uses the SPI backend to avoid contending with the external strips for RMT
 * channels.
 *
 * @param None.
 * @return None.
 */
void hal_led_init(void)
{
    /** Basic LED configuration: GPIO, LED count, and WS2812 color order. */
    led_strip_config_t strip_cfg = {
        .strip_gpio_num = LED_PIN,
        .max_leds       = 1,
        .led_model      = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };

    /** SPI backend configuration: uses the default clock source and enables DMA. */
    led_strip_spi_config_t spi_cfg = {
        .clk_src        = SPI_CLK_SRC_DEFAULT,
        .spi_bus        = LED_SPI_HOST,
        .flags.with_dma = true,
    };
    esp_err_t err = led_strip_new_spi_device(&strip_cfg, &spi_cfg, &strip);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "status LED init failed: %s (LED disabled)", esp_err_to_name(err));
        strip = NULL;
        return;
    }
    led_strip_clear(strip);
}

/**
 * @brief Set the RGB LED color.
 *
 * @param r Red brightness, range 0 to 255.
 * @param g Green brightness, range 0 to 255.
 * @param b Blue brightness, range 0 to 255.
 * @return None.
 */
void hal_led_set_color(uint8_t r, uint8_t g, uint8_t b)
{
    if (strip == NULL) {
        return;
    }
    led_strip_set_pixel(strip, 0, r, g, b);
    led_strip_refresh(strip);
}

/**
 * @brief Turn off the RGB LED.
 *
 * @param None.
 * @return None.
 */
void hal_led_clear(void)
{
    if (strip == NULL) {
        return;
    }
    led_strip_clear(strip);
}
