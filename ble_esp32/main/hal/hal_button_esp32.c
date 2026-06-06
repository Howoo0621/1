#include "hal_button.h"
#include "board_config.h"
#include "driver/gpio.h"

/** @brief Mapping table from button index to GPIO number. */
static const gpio_num_t s_button_gpio[HAL_BUTTON_COUNT] = {
    [HAL_BUTTON_INDEX_BUT1] = (gpio_num_t)BUTTON1_PIN,
    [HAL_BUTTON_INDEX_BUT2] = (gpio_num_t)BUTTON2_PIN,
    [HAL_BUTTON_INDEX_BOOT] = (gpio_num_t)BUTTON_BOOT_PIN,
};

/**
 * @brief Initialize all button input GPIOs (input mode, pull-up enabled).
 *
 * @param None.
 * @return None.
 */
void hal_button_init(void)
{
    /** GPIO configuration: input, pull-up, no interrupt; debouncing is done by upper-layer polling. */
    uint64_t pin_mask = 0;
    for (int i = 0; i < HAL_BUTTON_COUNT; i++) {
        pin_mask |= (1ULL << s_button_gpio[i]);
    }

    gpio_config_t io_cfg = {
        .pin_bit_mask = pin_mask,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_cfg);
}

/**
 * @brief Read whether the specified button is currently pressed.
 *
 * @param index Button index, range 0 to HAL_BUTTON_COUNT-1.
 * @return true if pressed, false if released or the index is invalid.
 */
bool hal_button_is_pressed(uint8_t index)
{
    if (index >= HAL_BUTTON_COUNT) {
        return false;
    }
    /* Active-low: reading 0 means pressed. */
    return gpio_get_level(s_button_gpio[index]) == 0;
}
