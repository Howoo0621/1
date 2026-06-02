#include "hal_uart.h"
#include "board_config.h"

#include "driver/uart.h"
/**
 * @brief Initialize the UART peripheral and driver buffers.
 *
 * @param None.
 * @return None.
 */
void hal_uart_init(void)
{
    /** UART communication parameter configuration; currently 115200-8-N-1, no hardware flow control. */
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
 * @brief Read data from the UART receive buffer.
 *
 * @param buf Output buffer used to store the bytes read.
 * @param max_len Maximum number of bytes to read; must be less than or equal to the actual capacity of buf.
 * @param timeout_ms Read-wait timeout, in milliseconds.
 * @return int Number of bytes actually read; returns 0 on timeout or when no data is available.
 */
int hal_uart_read(uint8_t *buf, int max_len, uint32_t timeout_ms)
{
    return uart_read_bytes(UART_PORT_NUM, buf, max_len, pdMS_TO_TICKS(timeout_ms));
}

/**
 * @brief Write raw bytes to the host UART (used by the OTA XMODEM handshake).
 */
int hal_uart_write(const uint8_t *data, int len)
{
    return uart_write_bytes(UART_PORT_NUM, (const char *)data, len);
}
