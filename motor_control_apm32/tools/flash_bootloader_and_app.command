#!/usr/bin/env bash
# Provision a slave for firmware-over-CAN: flash the 16 KB CAN bootloader at
# 0x08000000 AND the application at 0x08004000 over SWD, in one shot.
#
# Use this for the first-time install (or to recover a node). After this, the
# application can be updated in the field over CAN with motor_control_apm32/tools/ota_flash.py.
#
# Like probe_and_flash.command, this uses the NRST-not-wired software-reset
# (AIRCR SYSRESETREQ) flash path; the "BUG: can't assert SRST" line is benign.
#
# Env overrides:
#   APP_ELF=<path>   application ELF (default: build-gcc production app)
set -euo pipefail

APM32_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$APM32_DIR"

BL_DIR="bootloader"
BL_BUILD="$BL_DIR/build-gcc"
BL_ELF="$BL_BUILD/dc_motor_bootloader.elf"
APP_ELF="${APP_ELF:-GPIO_Toggle/build-gcc/motor_control_apm32.elf}"
CFG="$APM32_DIR/openocd/apm32f103cb.cfg"

bold() { printf "\033[1m%s\033[0m\n" "$*"; }

bold "[1/3] Building the bootloader (if needed)"
if [ ! -f "$BL_BUILD/build.ninja" ]; then
    cmake -S "$BL_DIR" -B "$BL_BUILD" -G Ninja \
          -DCMAKE_TOOLCHAIN_FILE="$APM32_DIR/cmake/arm-none-eabi.cmake" \
          -DCMAKE_BUILD_TYPE=MinSizeRel
fi
cmake --build "$BL_BUILD"

[ -f "$BL_ELF" ]  || { echo "missing $BL_ELF";  exit 1; }
[ -f "$APP_ELF" ] || { echo "missing $APP_ELF (build the app first)"; exit 1; }

bold "[2/3] Flashing bootloader (0x08000000) + application (0x08004000)"
echo "  bootloader: $BL_ELF"
echo "  application: $APP_ELF"
openocd -f "$CFG" \
    -c "reset_config none" -c "adapter speed 480" \
    -c "init" -c "halt" \
    -c "mww 0xE000ED0C 0x05FA0004" -c "sleep 50" -c "halt" \
    -c "mww 0xE000E010 0" -c "reg primask 1" \
    -c "flash write_image erase $BL_ELF"  -c "verify_image $BL_ELF" \
    -c "flash write_image erase $APP_ELF" -c "verify_image $APP_ELF" \
    -c "mww 0xE000ED0C 0x05FA0004" -c "sleep 100" -c "shutdown"

bold "[3/3] Done — board boots via the CAN bootloader into the application."
echo "  Field updates afterwards: motor_control_apm32/tools/ota_flash.py --port <master-uart> --node <id> <app.bin>"
