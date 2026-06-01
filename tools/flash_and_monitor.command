#!/usr/bin/env bash
# Convenience wrapper: build, flash via SWD (auto-detected probe), then
# immediately attach a UART1 serial monitor so you see the boot banner.

set -euo pipefail
REPO_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

# Run the existing flash helper non-interactively (it pauses at the end; we
# inject "return" so the window proceeds straight into the monitor).
printf '\n' | "$REPO_ROOT/tools/probe_and_flash.command"

echo
echo "------------------------------------------------------------"
echo "Flash complete. Attaching UART1 monitor (Ctrl+] to exit)."
echo "------------------------------------------------------------"
echo

exec "$REPO_ROOT/tools/monitor_uart.command"
