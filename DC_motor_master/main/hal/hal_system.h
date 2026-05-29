#pragma once

#include <stdint.h>

/*
 * 系统级硬件抽象层接口。
 * 封装操作系统相关的基础能力，例如延时，便于后续移植到不同 RTOS 或裸机环境。
 */

/**
 * @brief 当前任务阻塞延时指定毫秒数。
 *
 * @param ms 延时时长，单位毫秒。
 * @return 无。
 */
void hal_delay_ms(uint32_t ms);

/**
 * @brief 获取系统运行时间（毫秒）
 *
 * 返回系统从启动到当前时刻经过的毫秒数。
 *
 * @return 系统运行毫秒数
 */
uint32_t hal_system_get_tick_ms(void);
