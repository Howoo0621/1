#!/usr/bin/env bash
# Attach a serial monitor to the APM32 USART1 debug port.
#
# Firmware setup (motor_control_apm32/GPIO_Toggle):
#     USART1, default remap → PA9 = TX, PA10 = RX
#     115200 baud, 8 data bits, no parity, 1 stop bit, no flow control
#
# Wiring (target ↔ USB-UART bridge on the host side):
#     APM32 PA9  (TX) ─── RX  WCH USB-UART
#     APM32 PA10 (RX) ─── TX  WCH USB-UART
#     APM32 GND       ─── GND
#     (Do NOT cross-connect 3V3/5V unless the target is otherwise unpowered.)
#
# Usage:
#     ./motor_control_apm32/tools/monitor_uart.command                 # auto-pick first /dev/cu.wchusbserial*
#     APM32_PORT=/dev/cu.usbserial-XYZ ./motor_control_apm32/tools/monitor_uart.command
#     APM32_BAUD=921600 ./motor_control_apm32/tools/monitor_uart.command

set -euo pipefail

BAUD="${APM32_BAUD:-115200}"

if [[ -z "${APM32_PORT:-}" ]]; then
    APM32_PORT="$(/bin/ls /dev/cu.wchusbserial* 2>/dev/null | head -1 || true)"
fi
if [[ -z "${APM32_PORT:-}" ]]; then
    APM32_PORT="$(/bin/ls /dev/cu.usbserial* /dev/cu.SLAB_USBtoUART 2>/dev/null | head -1 || true)"
fi
if [[ -z "${APM32_PORT:-}" ]]; then
    echo "No USB-UART found under /dev/cu.*. Plug the bridge in and re-run."
    exit 1
fi

echo "Opening $APM32_PORT @ ${BAUD} baud (Ctrl+] to exit)"
echo

# Prefer pyserial's miniterm (ships with conda env). Fallback to screen.
if command -v python3 >/dev/null 2>&1 && python3 -c "import serial.tools.miniterm" 2>/dev/null; then
    exec python3 -m serial.tools.miniterm \
        --raw \
        --eol LF \
        --exit-char 29 \
        "$APM32_PORT" "$BAUD"
else
    echo "(pyserial not installed; using \`screen\`. Exit with Ctrl+A then K then Y.)"
    exec screen "$APM32_PORT" "$BAUD"
fi
