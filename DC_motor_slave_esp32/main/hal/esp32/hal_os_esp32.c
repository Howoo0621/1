/**
 * @file hal_os_esp32.c
 * @brief ESP32 FreeRTOS 操作系统抽象层实现
 *
 * 封装 FreeRTOS 的任务延时和系统节拍获取接口。
 */

#include "hal/hal_os.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void hal_os_delay_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

uint32_t hal_os_get_tick_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}
