#pragma once

#include <stdint.h>

/*
 * System-level hardware abstraction layer interface.
 * Wraps OS-related primitives such as delays, easing later porting to a
 * different RTOS or bare-metal environment.
 */

/**
 * @brief Block the current task for the specified number of milliseconds.
 *
 * @param ms Delay duration, in milliseconds.
 * @return None.
 */
void hal_delay_ms(uint32_t ms);

/**
 * @brief Get the system uptime (milliseconds)
 *
 * Returns the number of milliseconds elapsed since system startup.
 *
 * @return System uptime in milliseconds
 */
uint32_t hal_system_get_tick_ms(void);
