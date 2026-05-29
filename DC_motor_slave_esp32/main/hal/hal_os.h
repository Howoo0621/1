/**
 * @file hal_os.h
 * @brief 操作系统抽象层接口
 *
 * 封装 RTOS / 裸机环境下的延时和时间获取功能，
 * 使 APP 层代码不直接依赖具体的 RTOS API。
 */

#ifndef HAL_OS_H
#define HAL_OS_H

#include <stdint.h>

/**
 * @brief 毫秒级延时
 *
 * 在 RTOS 环境下让出 CPU（任务级延时），
 * 在裸机环境下为忙等待。
 *
 * @param ms  延时时长，单位毫秒
 */
void hal_os_delay_ms(uint32_t ms);

/**
 * @brief 获取系统运行时间（毫秒）
 *
 * 返回系统从启动到当前时刻经过的毫秒数。
 *
 * @return  系统运行毫秒数
 */
uint32_t hal_os_get_tick_ms(void);

#endif /* HAL_OS_H */
