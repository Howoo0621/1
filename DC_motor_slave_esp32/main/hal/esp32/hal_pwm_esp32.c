/**
 * @file hal_pwm_esp32.c
 * @brief ESP32 MCPWM 驱动实现
 *
 * 使用 ESP32 MCPWM 外设实现双通道 PWM 输出，用于 H桥直流电机驱动。
 * PWM 频率固定 5kHz，分辨率 2000 ticks。
 */

#include "hal/hal_pwm.h"
#include "driver/mcpwm_prelude.h"
#include "esp_log.h"
#include <stdlib.h>

/** @brief 定时器内部时钟频率 (Hz) */
#define MCPWM_RESOLUTION_HZ  10000000

/** @brief PWM 周期 ticks 数，10MHz / 2000 = 5kHz */
#define MCPWM_PERIOD_TICKS   2000

/** @brief PWM 速度值的最大绝对值 */
#define PWM_SPEED_MAX        10000

static const char *TAG = "HAL_PWM";

static mcpwm_timer_handle_t s_timer = NULL;
static mcpwm_oper_handle_t  s_oper  = NULL;
static mcpwm_cmpr_handle_t  s_cmpr  = NULL;
static mcpwm_gen_handle_t   s_gena  = NULL;
static mcpwm_gen_handle_t   s_genb  = NULL;

int hal_pwm_init(int pin_a, int pin_b)
{
    mcpwm_timer_config_t timer_config = {
        .group_id      = 0,
        .clk_src       = MCPWM_TIMER_CLK_SRC_DEFAULT,
        .resolution_hz = MCPWM_RESOLUTION_HZ,
        .count_mode    = MCPWM_TIMER_COUNT_MODE_UP,
        .period_ticks  = MCPWM_PERIOD_TICKS,
    };
    ESP_ERROR_CHECK(mcpwm_new_timer(&timer_config, &s_timer));

    mcpwm_operator_config_t operator_config = {
        .group_id = 0,
    };
    ESP_ERROR_CHECK(mcpwm_new_operator(&operator_config, &s_oper));
    ESP_ERROR_CHECK(mcpwm_operator_connect_timer(s_oper, s_timer));

    mcpwm_comparator_config_t comparator_config = {
        .flags.update_cmp_on_tez = true,
    };
    ESP_ERROR_CHECK(mcpwm_new_comparator(s_oper, &comparator_config, &s_cmpr));

    mcpwm_generator_config_t gena_config = { .gen_gpio_num = pin_a };
    mcpwm_generator_config_t genb_config = { .gen_gpio_num = pin_b };
    ESP_ERROR_CHECK(mcpwm_new_generator(s_oper, &gena_config, &s_gena));
    ESP_ERROR_CHECK(mcpwm_new_generator(s_oper, &genb_config, &s_genb));

    ESP_ERROR_CHECK(mcpwm_generator_set_force_level(s_gena, 0, true));
    ESP_ERROR_CHECK(mcpwm_generator_set_force_level(s_genb, 0, true));

    ESP_ERROR_CHECK(mcpwm_timer_enable(s_timer));
    ESP_ERROR_CHECK(mcpwm_timer_start_stop(s_timer, MCPWM_TIMER_START_NO_STOP));

    ESP_LOGI(TAG, "MCPWM initialized: pin_a=%d, pin_b=%d, freq=5kHz", pin_a, pin_b);
    return 0;
}

void hal_pwm_set_speed(int speed)
{
    if (speed > PWM_SPEED_MAX)  speed = PWM_SPEED_MAX;
    if (speed < -PWM_SPEED_MAX) speed = -PWM_SPEED_MAX;

    uint32_t compare_val = (abs(speed) * MCPWM_PERIOD_TICKS) / PWM_SPEED_MAX;
    ESP_ERROR_CHECK(mcpwm_comparator_set_compare_value(s_cmpr, compare_val));

    if (speed > 0) {
        mcpwm_generator_set_force_level(s_genb, 0, true);
        mcpwm_generator_set_force_level(s_gena, -1, true);
        mcpwm_generator_set_action_on_timer_event(s_gena,
            MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP,
                                          MCPWM_TIMER_EVENT_EMPTY,
                                          MCPWM_GEN_ACTION_HIGH));
        mcpwm_generator_set_action_on_compare_event(s_gena,
            MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP,
                                            s_cmpr,
                                            MCPWM_GEN_ACTION_LOW));
    } else if (speed < 0) {
        mcpwm_generator_set_force_level(s_gena, 0, true);
        mcpwm_generator_set_force_level(s_genb, -1, true);
        mcpwm_generator_set_action_on_timer_event(s_genb,
            MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP,
                                          MCPWM_TIMER_EVENT_EMPTY,
                                          MCPWM_GEN_ACTION_HIGH));
        mcpwm_generator_set_action_on_compare_event(s_genb,
            MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP,
                                            s_cmpr,
                                            MCPWM_GEN_ACTION_LOW));
    } else {
        mcpwm_generator_set_force_level(s_gena, 0, true);
        mcpwm_generator_set_force_level(s_genb, 0, true);
    }
}
