#include "ble_message.h"
#include "hal_ble.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

/**
 * @brief 通过UART和BLE同时发送固定字符串消息
 */
void ble_message_send(const char *msg)
{
    if (msg == NULL) {
        return;
    }
    
    // 通过UART发送
    printf("%s", msg);
    
    // 通过BLE发送
    hal_ble_send((const uint8_t*)msg, strlen(msg));
}

/**
 * @brief 通过UART和BLE同时发送格式化消息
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
