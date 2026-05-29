#include "config_mgr.h"
#include "app_config.h"
#include "hal_storage.h"

/** @brief 当前系统运行配置，启动时使用默认值，随后由 NVS 中保存的值覆盖。 */
static system_config_t cfg = {
    .max_diff           = DEFAULT_MAX_DIFF,
    .async_delay        = DEFAULT_ASYNC_DELAY,
    .min_pwm            = DEFAULT_MIN_PWM,
    .timeout_s          = DEFAULT_TIMEOUT_S,
    .report_s           = DEFAULT_REPORT_S,
    .motor_start_delay  = DEFAULT_MOTOR_START_DELAY
};

/**
 * @brief 初始化配置管理器，从持久化存储加载配置，缺省项使用默认值。
 *
 * @param 无。
 * @return 无。
 */
void config_mgr_init(void)
{
    hal_storage_init();

    /** 从持久化存储读取出的临时整数值。 */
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
 * @brief 保存当前运行配置到持久化存储。
 *
 * @param 无。
 * @return 无。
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
 * @brief 获取当前运行配置对象。
 *
 * @param 无。
 * @return system_config_t* 配置结构体指针，调用者可读取或修改其中字段。
 */
system_config_t *config_mgr_get(void)
{
    return &cfg;
}
