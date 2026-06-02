#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_idf_version.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#include "board_config.h"
#include "app_config.h"

#include "hal_can.h"
#include "hal_uart.h"
#include "hal_led.h"
#include "hal_system.h"
#include "hal_ble.h"

#include "config_mgr.h"
#include "gateway.h"
#include "indicator.h"
#include "ble_message.h"
#include "buttons.h"
#include "lightshow.h"

/** @brief ESP-IDF log tag, used to distinguish log output from this module. */
static const char *TAG = "GATEWAY_CTRL";

/** @brief BLE receive buffer, used to accumulate BLE data packets. */
static char ble_line_buf[256];
static int ble_line_pos = 0;

/**
 * @brief BLE receive-data callback, handles commands from the iOS device.
 */
static void ble_rx_callback(const uint8_t *data, uint16_t len)
{
    for (int i = 0; i < len; i++) {
        if (data[i] == '\n' || data[i] == '\r') {
            if (ble_line_pos > 0) {
                ble_line_buf[ble_line_pos] = '\0';
                ESP_LOGI(TAG, "[BLE RX] %s", ble_line_buf);
                gateway_process_line(ble_line_buf);
                ble_line_pos = 0;
            }
        } else if (ble_line_pos < (int)sizeof(ble_line_buf) - 1) {
            ble_line_buf[ble_line_pos++] = data[i];
        }
    }
}

/**
 * @brief UART receive task; reads host text commands line by line and passes them to the gateway module for parsing.
 *
 * @param arg FreeRTOS task argument, currently unused; NULL may be passed.
 * @return None. This task is an infinite loop and never returns.
 */
static void uart_rx_task(void *arg)
{
    (void)arg;

    /** UART raw receive buffer, temporarily holds the bytes read this time. */
    uint8_t data[256];

    /** Single-line command buffer; processed as a complete command once a newline is accumulated. */
    char    line_buf[256];

    /** Current write position in line_buf, also represents the current line length. */
    int     line_pos = 0;

    while (1) {
        /** Number of bytes read from UART this time. */
        int len = hal_uart_read(data, sizeof(data) - 1, 10);
        for (int i = 0; i < len; i++) {
            if (data[i] == '\n' || data[i] == '\r') {
                if (line_pos > 0) {
                    line_buf[line_pos] = '\0';
                    gateway_process_line(line_buf);
                    line_pos = 0;
                }
            } else if (line_pos < (int)sizeof(line_buf) - 1) {
                line_buf[line_pos++] = data[i];
            }
        }
    }
}

/**
 * @brief Map an esp_reset_reason_t value to a short human-readable string.
 */
static const char *reset_reason_str(esp_reset_reason_t r)
{
    switch (r) {
        case ESP_RST_POWERON:   return "POWERON";
        case ESP_RST_EXT:       return "EXT_PIN";
        case ESP_RST_SW:        return "SW";
        case ESP_RST_PANIC:     return "PANIC";        /* crash / abort() */
        case ESP_RST_INT_WDT:   return "INT_WDT";
        case ESP_RST_TASK_WDT:  return "TASK_WDT";
        case ESP_RST_WDT:       return "OTHER_WDT";
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
        case ESP_RST_BROWNOUT:  return "BROWNOUT";
        case ESP_RST_SDIO:      return "SDIO";
        default:                return "UNKNOWN";
    }
}

/**
 * @brief Print chip, firmware and reset diagnostics at boot.
 *
 * A reset reason of PANIC / *_WDT here on every boot indicates a boot-loop
 * (a crash before this point), which is a common cause of "BLE never appears".
 */
static void log_boot_diagnostics(void)
{
    esp_chip_info_t chip = {0};
    esp_chip_info(&chip);
    esp_reset_reason_t reason = esp_reset_reason();

    ESP_LOGI(TAG, "==================== BOOT DIAGNOSTICS ====================");
    ESP_LOGI(TAG, "Reset reason : %s", reset_reason_str(reason));
    ESP_LOGI(TAG, "Chip         : cores=%d rev=%d features=0x%lx",
             chip.cores, chip.revision, (unsigned long)chip.features);
    ESP_LOGI(TAG, "IDF version  : %s", esp_get_idf_version());
    ESP_LOGI(TAG, "Free heap    : %lu bytes (min ever %lu)",
             (unsigned long)esp_get_free_heap_size(),
             (unsigned long)esp_get_minimum_free_heap_size());
    ESP_LOGI(TAG, "=========================================================");
}

/**
 * @brief Map a hal_can_state_t to a short human-readable string.
 */
static const char *can_state_str(hal_can_state_t s)
{
    switch (s) {
        case HAL_CAN_STATE_RUNNING: return "RUNNING";
        case HAL_CAN_STATE_BUS_OFF: return "BUS_OFF";
        case HAL_CAN_STATE_STOPPED: return "STOPPED";
        default:                    return "UNKNOWN";
    }
}

/**
 * @brief Dedicated diagnostics task: prints comprehensive system / BLE / CAN
 *        status to the serial console at a fixed cadence.
 *
 * Runs independently of the host report interval (report_s) and of the main
 * control loop, so the serial terminal always shows live status — even when
 * the CAN bus is quiet or the main loop is busy. This is the "print all info"
 * debug channel.
 *
 * @param arg Unused FreeRTOS task argument.
 */
static void diagnostics_task(void *arg)
{
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(1000);

    while (1) {
        /* --- System --- */
        ESP_LOGI(TAG, "---------------- DIAG ----------------");
        ESP_LOGI(TAG, "[SYS] uptime=%llus free_heap=%lu min_heap=%lu",
                 (unsigned long long)(esp_timer_get_time() / 1000000ULL),
                 (unsigned long)esp_get_free_heap_size(),
                 (unsigned long)esp_get_minimum_free_heap_size());

        /* --- BLE --- */
        hal_ble_log_status();

        /* --- CAN --- */
        hal_can_state_t cs = hal_can_get_state();
        uint8_t tec = 0, rec = 0;
        bool have_ec = hal_can_get_error_counters(&tec, &rec);
        if (have_ec) {
            ESP_LOGI(TAG, "[CAN] state=%s TEC=%u REC=%u", can_state_str(cs), tec, rec);
        } else {
            ESP_LOGI(TAG, "[CAN] state=%s (error counters unavailable)", can_state_str(cs));
        }

        vTaskDelay(period);
    }
}

/**
 * @brief ESP-IDF application entry function; initializes all modules and runs the main control loop.
 *
 * @param None.
 * @return None. This function enters an infinite loop and never returns.
 */
void app_main(void)
{
    log_boot_diagnostics();

    config_mgr_init();

    hal_can_init();
    hal_uart_init();
    hal_led_init();

    /* Buttons and external LED strips (two independent lighting-effect state machines). */
    buttons_init();
    lightshow_init();

    gateway_init();

    /* Initialize the BLE pass-through service. */
    if (hal_ble_init(ble_rx_callback)) {
        ESP_LOGI(TAG, "BLE pass-through service started, supports iOS connections");
    } else {
        ESP_LOGE(TAG, "BLE initialization failed");
    }

    hal_delay_ms(200);
    gateway_broadcast_config();

    ESP_LOGI(TAG, "Gateway (ESP32-C3) Started. Local motor control disabled.");
    ESP_LOGI(TAG, "Communication interfaces: UART + BLE (dual channel)");

    xTaskCreate(uart_rx_task, "uart_rx", 4096, NULL, 5, NULL);

    /* Dedicated serial diagnostics: prints SYS/BLE/CAN status every second,
     * independent of the host report interval, so the serial terminal always
     * shows live status for debugging. */
    xTaskCreate(diagnostics_task, "diag", 4096, NULL, 3, NULL);

    /* Status reporting timer, in milliseconds; cleared once the configured period is reached. */
    uint32_t report_timer = 0;

    while (1) {
        gateway_can_health_check();
        gateway_can_rx_handler();
        gateway_update_motor_queue();

        hal_delay_ms(CONTROL_LOOP_MS);
        report_timer += CONTROL_LOOP_MS;

        indicator_tick();

        /* Poll buttons: button 1 switches strip 1's pattern, button 2 switches strip 2's pattern. */
        uint32_t btn_events = buttons_poll();
        if (btn_events & BUTTON1_EVENT_BIT) {
            lightshow_next_pattern(0);
        }
        if (btn_events & BUTTON2_EVENT_BIT) {
            lightshow_next_pattern(1);
        }

        /* Advance the lighting-effect animation of both external LED strips. */
        lightshow_tick();

        /* Pointer to the current system configuration, used to read the status reporting period. */
        system_config_t *cfg = config_mgr_get();

        /* Current status reporting interval, in milliseconds; falls back to 1000 ms if the configuration is invalid. */
        uint32_t report_interval_ms = (cfg->report_s > 0) ? (uint32_t)cfg->report_s * 1000U : 1000U;
        if (report_timer >= report_interval_ms) {
            ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%d, \"status\":\"gateway_alive\"}\n", GATEWAY_JSON_ID);

            /* Serial diagnostics: uptime, heap and live BLE status so the
             * device can be debugged over UART even with no host connected. */
            ESP_LOGI(TAG, "[STATUS] uptime=%llus free_heap=%lu bytes",
                     (unsigned long long)(esp_timer_get_time() / 1000000ULL),
                     (unsigned long)esp_get_free_heap_size());
            hal_ble_log_status();

            report_timer = 0;
        }
    }
}
