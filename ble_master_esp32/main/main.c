#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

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
 * @brief ESP-IDF application entry function; initializes all modules and runs the main control loop.
 *
 * @param None.
 * @return None. This function enters an infinite loop and never returns.
 */
void app_main(void)
{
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
            report_timer = 0;
        }
    }
}
