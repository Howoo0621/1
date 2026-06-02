#include "ble_message.h"
#include "hal_ble.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

/**
 * @brief Send a fixed string message over both UART and BLE.
 */
void ble_message_send(const char *msg)
{
    if (msg == NULL) {
        return;
    }

    // Send over UART
    printf("%s", msg);

    // Send over BLE
    hal_ble_send((const uint8_t*)msg, strlen(msg));
}

/**
 * @brief Send a formatted message over both UART and BLE.
 */
void ble_message_send_fmt(const char *format, ...)
{
    if (format == NULL) {
        return;
    }
    
    char buffer[256];
    va_list args;
    
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    
    ble_message_send(buffer);
}
