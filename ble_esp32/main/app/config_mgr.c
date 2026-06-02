#include "config_mgr.h"
#include "app_config.h"
#include "hal_storage.h"

/** @brief Current system runtime configuration; starts with defaults, then overridden by values saved in NVS. */
static system_config_t cfg = {
    .max_diff           = DEFAULT_MAX_DIFF,
    .async_delay        = DEFAULT_ASYNC_DELAY,
    .min_pwm            = DEFAULT_MIN_PWM,
    .timeout_s          = DEFAULT_TIMEOUT_S,
    .report_s           = DEFAULT_REPORT_S,
    .motor_start_delay  = DEFAULT_MOTOR_START_DELAY
};

/**
 * @brief Initialize the configuration manager, loading config from persistent storage and using defaults for missing items.
 *
 * @param None.
 * @return None.
 */
void config_mgr_init(void)
{
    hal_storage_init();

    /** Temporary integer value read from persistent storage. */
    int32_t val;
    if (hal_storage_read_i32("max_diff", &val))
        cfg.max_diff = (float)val;
    if (hal_storage_read_i32("async_delay", &val))
        cfg.async_delay = (int)val;
    if (hal_storage_read_i32("min_pwm", &val))
        cfg.min_pwm = (int)val;
    if (hal_storage_read_i32("timeout_s", &val))
        cfg.timeout_s = (int)val;
    if (hal_storage_read_i32("report_s", &val))
        cfg.report_s = (int)val;
    if (hal_storage_read_i32("motor_start_delay", &val))
        cfg.motor_start_delay = (int)val;
}

/**
 * @brief Save the current runtime configuration to persistent storage.
 *
 * @param None.
 * @return None.
 */
void config_mgr_save(void)
{
    hal_storage_write_i32("max_diff",           (int32_t)cfg.max_diff);
    hal_storage_write_i32("async_delay",        (int32_t)cfg.async_delay);
    hal_storage_write_i32("min_pwm",            (int32_t)cfg.min_pwm);
    hal_storage_write_i32("timeout_s",          (int32_t)cfg.timeout_s);
    hal_storage_write_i32("report_s",           (int32_t)cfg.report_s);
    hal_storage_write_i32("motor_start_delay",  (int32_t)cfg.motor_start_delay);
    hal_storage_commit();
}

/**
 * @brief Get the current runtime configuration object.
 *
 * @param None.
 * @return system_config_t* Pointer to the configuration structure; callers may read or modify its fields.
 */
system_config_t *config_mgr_get(void)
{
    return &cfg;
}
