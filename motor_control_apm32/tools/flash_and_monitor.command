#!/usr/bin/env bash
# Convenience wrapper: build, flash via SWD (auto-detected probe), then
# immediately attach a UART1 serial monitor so you see the boot banner.

set -euo pipefail
APM32_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$APM32_DIR"

# Run the existing flash helper non-interactively (it pauses at the end; we
# inject "return" so the window proceeds straight into the monitor).
printf '\n' | "$APM32_DIR/tools/probe_and_flash.command"

echo
echo "------------------------------------------------------------"
echo "Flash complete. Attaching UART1 monitor (Ctrl+] to exit)."
echo "------------------------------------------------------------"
echo

exec "$APM32_DIR/tools/monitor_uart.command"
