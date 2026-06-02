#include "hal_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/**
 * @brief Block the current task for the specified number of milliseconds.
 *
 * @param ms Delay duration, in milliseconds.
 * @return None.
 */
void hal_delay_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

/**
 * @brief Get the system uptime (milliseconds)
 *
 * Returns the number of milliseconds elapsed since system startup.
 *
 * @return System uptime in milliseconds
 */
uint32_t hal_system_get_tick_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}
