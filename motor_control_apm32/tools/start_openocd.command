#!/usr/bin/env bash
# Launch OpenOCD as a long-running GDB server for interactive SWD debugging.
# Leave this terminal open and connect from another shell (or VS Code's
# cortex-debug "attach" config) on tcp/3333.
#
#   GDB:    arm-none-eabi-gdb app/build/motor_control_apm32.elf \
#               -ex 'target extended-remote :3333' \
#               -ex 'monitor reset halt'
#   Telnet: telnet localhost 4444   (OpenOCD command shell)
#
# Override the probe via OPENOCD_INTERFACE, e.g.:
#   OPENOCD_INTERFACE=interface/cmsis-dap.cfg ./motor_control_apm32/tools/start_openocd.command

set -euo pipefail
APM32_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"

exec openocd \
    -f "$APM32_DIR/openocd/apm32f103cb.cfg" \
    -c "gdb_port 3333" \
    -c "telnet_port 4444" \
    -c "tcl_port 6666" \
    -c "init" \
    -c "reset halt"
