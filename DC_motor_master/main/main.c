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

/** @brief ESP-IDF 日志标签，用于区分本模块输出的日志来源。 */
static const char *TAG = "GATEWAY_CTRL";

/** @brief BLE接收缓冲区，用于累积BLE数据包 */
static char ble_line_buf[256];
static int ble_line_pos = 0;

/**
 * @brief BLE接收数据回调函数，处理来自iOS设备的命令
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
 * @brief UART 接收任务，按行读取上位机文本命令并交给网关模块解析。
 *
 * @param arg FreeRTOS 任务参数，当前未使用，可传入 NULL。
 * @return 无。该任务为永久循环，不会主动返回。
 */
static void uart_rx_task(void *arg)
{
    (void)arg;

    /** UART 原始接收缓冲区，暂存本次读取到的字节。 */
    uint8_t data[256];

    /** 单行命令缓冲区，累积到换行符后作为完整命令处理。 */
    char    line_buf[256];

    /** 当前 line_buf 已写入的位置，也表示当前行长度。 */
    int     line_pos = 0;

    while (1) {
        /** 本次从 UART 读取到的字节数。 */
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
 * @brief ESP-IDF 应用入口函数，初始化各模块并运行主控制循环。
 *
 * @param 无。
 * @return 无。该函数进入永久循环，不会主动返回。
 */
void app_main(void)
{
    config_mgr_init();

    hal_can_init();
    hal_uart_init();
    hal_led_init();

    gateway_init();

    /* 初始化 BLE 透传服务 */
    if (hal_ble_init(ble_rx_callback)) {
        ESP_LOGI(TAG, "BLE 透传服务已启动，支持 iOS 连接");
    } else {
        ESP_LOGE(TAG, "BLE 初始化失败");
    }

    hal_delay_ms(200);
    gateway_broadcast_config();

    ESP_LOGI(TAG, "Gateway (ESP32-C3) Started. Local motor control disabled.");
    ESP_LOGI(TAG, "通信接口: UART + BLE (双通道)");

    xTaskCreate(uart_rx_task, "uart_rx", 4096, NULL, 5, NULL);

    /* 状态上报计时器，单位毫秒，达到配置周期后清零。 */
    uint32_t report_timer = 0;

    while (1) {
        gateway_can_health_check();
        gateway_can_rx_handler();
        gateway_update_motor_queue();

        hal_delay_ms(CONTROL_LOOP_MS);
        report_timer += CONTROL_LOOP_MS;

        indicator_tick();

        /* 当前系统配置指针，用于读取状态上报周期。 */
        system_config_t *cfg = config_mgr_get();

        /* 当前状态上报间隔，单位毫秒；配置非法时回退到 1000 ms。 */
        uint32_t report_interval_ms = (cfg->report_s > 0) ? (uint32_t)cfg->report_s * 1000U : 1000U;
        if (report_timer >= report_interval_ms) {
            ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%d, \"status\":\"gateway_alive\"}\n", GATEWAY_JSON_ID);
            report_timer = 0;
        }
    }
}
