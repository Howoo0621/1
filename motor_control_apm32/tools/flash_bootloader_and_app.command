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
#   APP_ELF=<path>   application ELF (default: app/build/motor_control_apm32.elf)
#   BL_BUILD=<path>  bootloader build dir (default: bootloader/build)
set -euo pipefail

APM32_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$APM32_DIR"

BL_DIR="bootloader"
BL_BUILD="${BL_BUILD:-$BL_DIR/build}"
if [ ! -f "$BL_BUILD/build.ninja" ] && [ ! -f "$BL_BUILD/Makefile" ] && [ -d "$BL_DIR/build-gcc" ] && { [ -f "$BL_DIR/build-gcc/build.ninja" ] || [ -f "$BL_DIR/build-gcc/Makefile" ]; }; then
    BL_BUILD="$BL_DIR/build-gcc"
fi
APP_BUILD_DIR="${APP_BUILD_DIR:-app/build}"
if [ ! -f "$APP_BUILD_DIR/build.ninja" ] && [ ! -f "$APP_BUILD_DIR/Makefile" ] && [ -d "app/build-gcc" ] && { [ -f "app/build-gcc/build.ninja" ] || [ -f "app/build-gcc/Makefile" ]; }; then
    APP_BUILD_DIR="app/build-gcc"
fi
BL_ELF="$BL_BUILD/dc_motor_bootloader.elf"
APP_ELF="${APP_ELF:-$APP_BUILD_DIR/motor_control_apm32.elf}"
BL_BIN="$BL_BUILD/dc_motor_bootloader.bin"
APP_BIN="${APP_ELF%.elf}.bin"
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
[ -f "$BL_BIN" ]  || { echo "missing $BL_BIN";  exit 1; }
[ -f "$APP_BIN" ] || { echo "missing $APP_BIN (build the app first)"; exit 1; }

bold "[2/3] Flashing bootloader (0x08000000) + application (0x08004000)"
echo "  bootloader: $BL_BIN"
echo "  application: $APP_BIN"
openocd -f "$CFG" \
    -c "reset_config none" -c "adapter speed 480" \
    -c "init" -c "halt" \
    -c "mww 0xE000ED0C 0x05FA0004" -c "sleep 50" -c "halt" \
    -c "mww 0xE000E010 0" -c "reg primask 1" \
    -c "flash write_image erase $BL_BIN 0x08000000 bin"  -c "verify_image $BL_BIN 0x08000000 bin" \
    -c "flash write_image erase $APP_BIN 0x08004000 bin" -c "verify_image $APP_BIN 0x08004000 bin" \
    -c "mww 0xE000ED0C 0x05FA0004" -c "sleep 100" -c "shutdown"

bold "[3/4] Building the combined firmware image (bootloader + app)"
# A single 0x08000000-based image: bootloader padded to its 16 KB region,
# followed by the application. Handy as one archival artifact; the over-CAN
# combined update consumes the two .bin halves directly (see below).
COMBINED="$APM32_DIR/combined_firmware.bin"
if [ -f "$BL_BIN" ] && [ -f "$APP_BIN" ]; then
    # 16 KB of 0xFF (erased boot region), overlay the bootloader, append the app.
    dd if=/dev/zero bs=1 count=16384 2>/dev/null | LC_ALL=C tr '\000' '\377' > "$COMBINED"
    dd if="$BL_BIN" of="$COMBINED" conv=notrunc 2>/dev/null
    cat "$APP_BIN" >> "$COMBINED"
    echo "  wrote $COMBINED ($(wc -c < "$COMBINED" | tr -d ' ') bytes)"
else
    echo "  (skipped: missing $BL_BIN or $APP_BIN)"
fi

bold "[4/4] Done — board boots via the CAN bootloader into the application."
echo "  Field update, app only:  tools/ota_flash.py --port <master-uart> --node <id> $APP_BIN"
echo "  Field update, ENTIRE fw: tools/ota_flash.py --port <master-uart> --node <id> \\"
echo "                               --app $APP_BIN --bootloader $BL_BIN"
echo "  (combined flashes the app first, then the bootloader — keep power stable for the bootloader phase)"
