#include "hal_motor.h"
#include "board_config.h"
#include "app_config.h"
#include "driver/mcpwm_prelude.h"
#include "esp_err.h"
#include <stdlib.h>

/** @brief MCPWM 定时器句柄，负责产生 PWM 基准计数周期。 */
static mcpwm_timer_handle_t timer = NULL;

/** @brief MCPWM 操作器句柄，用于连接定时器、比较器和生成器。 */
static mcpwm_oper_handle_t  oper  = NULL;

/** @brief MCPWM 比较器句柄，通过比较值决定 PWM 占空比。 */
static mcpwm_cmpr_handle_t  cmpr  = NULL;

/** @brief H 桥 A 端 PWM 生成器句柄，对应 MOTOR_PIN_A。 */
static mcpwm_gen_handle_t   gena  = NULL;

/** @brief H 桥 B 端 PWM 生成器句柄，对应 MOTOR_PIN_B。 */
static mcpwm_gen_handle_t   genb  = NULL;

/**
 * @brief 初始化电机 MCPWM 外设和 H 桥输出引脚。
 *
 * @param 无。
 * @return 无。
 */
void hal_motor_init(void)
{
    /** MCPWM 定时器配置，定义 PWM 分辨率、计数方式和周期。 */
    mcpwm_timer_config_t timer_config = {
        .group_id      = 0,
        .clk_src       = MCPWM_TIMER_CLK_SRC_DEFAULT,
        .resolution_hz = MOTOR_MCPWM_RESOLUTION_HZ,
        .count_mode    = MCPWM_TIMER_COUNT_MODE_UP,
        .period_ticks  = MOTOR_MCPWM_PERIOD_TICKS,
    };
    ESP_ERROR_CHECK(mcpwm_new_timer(&timer_config, &timer));

    /** MCPWM 操作器配置，指定使用的 MCPWM 分组。 */
    mcpwm_operator_config_t operator_config = {
        .group_id = 0,
    };
    ESP_ERROR_CHECK(mcpwm_new_operator(&operator_config, &oper));
    ESP_ERROR_CHECK(mcpwm_operator_connect_timer(oper, timer));

    /** MCPWM 比较器配置，在定时器归零事件时更新比较值。 */
    mcpwm_comparator_config_t comparator_config = {
        .flags.update_cmp_on_tez = true,
    };
    ESP_ERROR_CHECK(mcpwm_new_comparator(oper, &comparator_config, &cmpr));

    /** H 桥 A 端 PWM 生成器配置。 */
    mcpwm_generator_config_t gena_config = { .gen_gpio_num = MOTOR_PIN_A };

    /** H 桥 B 端 PWM 生成器配置。 */
    mcpwm_generator_config_t genb_config = { .gen_gpio_num = MOTOR_PIN_B };
    ESP_ERROR_CHECK(mcpwm_new_generator(oper, &gena_config, &gena));
    ESP_ERROR_CHECK(mcpwm_new_generator(oper, &genb_config, &genb));

    ESP_ERROR_CHECK(mcpwm_generator_set_force_level(gena, 0, true));
    ESP_ERROR_CHECK(mcpwm_generator_set_force_level(genb, 0, true));

    ESP_ERROR_CHECK(mcpwm_timer_enable(timer));
    ESP_ERROR_CHECK(mcpwm_timer_start_stop(timer, MCPWM_TIMER_START_NO_STOP));
}

/**
 * @brief 设置电机输出速度和方向。
 *
 * @param speed 电机速度命令，范围 -10000 到 +10000；负数反转，正数正转，0 停止。
 * @return 无。
 */
void hal_motor_set_speed(int speed)
{
    if (speed > MOTOR_MAX_PWM)  speed = MOTOR_MAX_PWM;
    if (speed < -MOTOR_MAX_PWM) speed = -MOTOR_MAX_PWM;

    /** PWM 比较值，由速度绝对值映射到 MCPWM 周期计数范围。 */
    uint32_t compare_val = (abs(speed) * MOTOR_MCPWM_PERIOD_TICKS) / MOTOR_MAX_PWM;
    ESP_ERROR_CHECK(mcpwm_comparator_set_compare_value(cmpr, compare_val));

    if (speed > 0) {
        ESP_ERROR_CHECK(mcpwm_generator_set_force_level(genb, 0, true));
        ESP_ERROR_CHECK(mcpwm_generator_set_force_level(gena, -1, true));
        ESP_ERROR_CHECK(mcpwm_generator_set_action_on_timer_event(
            gena,
            MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP,
                                          MCPWM_TIMER_EVENT_EMPTY,
                                          MCPWM_GEN_ACTION_HIGH)));
        ESP_ERROR_CHECK(mcpwm_generator_set_action_on_compare_event(
            gena,
            MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP,
                                           cmpr,
                                           MCPWM_GEN_ACTION_LOW)));
    } else if (speed < 0) {
        ESP_ERROR_CHECK(mcpwm_generator_set_force_level(gena, 0, true));
        ESP_ERROR_CHECK(mcpwm_generator_set_force_level(genb, -1, true));
        ESP_ERROR_CHECK(mcpwm_generator_set_action_on_timer_event(
            genb,
            MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP,
                                          MCPWM_TIMER_EVENT_EMPTY,
                                          MCPWM_GEN_ACTION_HIGH)));
        ESP_ERROR_CHECK(mcpwm_generator_set_action_on_compare_event(
            genb,
            MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP,
                                           cmpr,
                                           MCPWM_GEN_ACTION_LOW)));
    } else {
        ESP_ERROR_CHECK(mcpwm_generator_set_force_level(gena, 0, true));
        ESP_ERROR_CHECK(mcpwm_generator_set_force_level(genb, 0, true));
    }
}
