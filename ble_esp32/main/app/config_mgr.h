#pragma once

#include <stdint.h>

/*
 * Runtime configuration management module.
 * Manages system parameters that must persist across reboots, and provides a
 * unified access point for the control, gateway and other modules.
 */

/**
 * @brief System runtime configuration structure.
 */
typedef struct {
    /** @brief Maximum allowed height difference between adjacent motors, in height units 0~254 (not angle). */
    float max_diff;

    /** @brief Command dispatch interval for multi-node commands, in milliseconds. */
    int   async_delay;

    /** @brief Minimum effective PWM, used for motor dead-zone compensation. */
    int   min_pwm;

    /** @brief Single-motion timeout, in seconds. */
    int   timeout_s;

    /** @brief Periodic status report interval, in seconds. */
    int   report_s;

    /** @brief Start interval between adjacent motors, in milliseconds. */
    int   motor_start_delay;
} system_config_t;

/**
 * @brief Initialize the configuration manager, loading config from persistent storage and using defaults for missing items.
 *
 * @param None.
 * @return None.
 */
void config_mgr_init(void);

/**
 * @brief Save the current runtime configuration to persistent storage.
 *
 * @param None.
 * @return None.
 */
void config_mgr_save(void);

/**
 * @brief Get the current runtime configuration object.
 *
 * @param None.
 * @return system_config_t* Pointer to the configuration structure; callers may read or modify its fields.
 */
system_config_t *config_mgr_get(void);
