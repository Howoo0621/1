#include "hal_uart.h"
#include "board_config.h"

#include "driver/uart.h"
/**
 * @brief 初始化 UART 外设和驱动缓冲区。
 *
 * @param 无。
 * @return 无。
 */
void hal_uart_init(void)
{
    /** UART 通信参数配置，当前使用 115200-8-N-1，无硬件流控。 */
    uart_config_t cfg = {
        .baud_rate  = 115200,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    uart_driver_install(UART_PORT_NUM, 1024, 0, 0, NULL, 0);
    uart_param_config(UART_PORT_NUM, &cfg);
}

/**
 * @brief 从 UART 接收缓冲区读取数据。
 *
 * @param buf 输出缓冲区，用于保存读取到的字节数据。
 * @param max_len 最多读取的字节数，必须小于或等于 buf 实际容量。
 * @param timeout_ms 读取等待超时时间，单位毫秒。
 * @return int 实际读取到的字节数；超时或无数据时返回 0。
 */
int hal_uart_read(uint8_t *buf, int max_len, uint32_t timeout_ms)
{
    return uart_read_bytes(UART_PORT_NUM, buf, max_len, pdMS_TO_TICKS(timeout_ms));
}
