#!/usr/bin/env bash
# Double-clickable helper for macOS. Auto-detects a connected SWD debug probe
# and flashes the APM32F103CB firmware over it.
#
# SWD probes handled (NRST is not routed on this board, so the flash drives an
# AIRCR software reset instead of SRST — see flash_via_openocd):
#   1. ST-Link V2/V3            → openocd -f interface/stlink.cfg
#   2. WCH-Link / WCH-LinkE     → openocd -f interface/wlink.cfg
#   3. CMSIS-DAP / DAPLink      → openocd -f interface/cmsis-dap.cfg
#   4. J-Link / SEGGER          → openocd -f interface/jlink.cfg
#
# UART ISP (stm32flash) is intentionally NOT supported: NRST isn't wired to the
# SWD header, so the chip can't be pulsed into the ROM bootloader. Use an SWD
# probe, or flash over CAN once the bootloader is installed (see ota_flash.py).

set -euo pipefail

# Resolve the repo root assuming this script lives in motor_control_apm32/tools/.
APM32_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$APM32_DIR"

BUILD_DIR="${BUILD_DIR:-app/build}"
if [ ! -f "$BUILD_DIR/build.ninja" ] && [ ! -f "$BUILD_DIR/Makefile" ] && [ -d "app/build-gcc" ] && { [ -f "app/build-gcc/build.ninja" ] || [ -f "app/build-gcc/Makefile" ]; }; then
    BUILD_DIR="app/build-gcc"
fi
ELF="$BUILD_DIR/motor_control_apm32.elf"

bold()   { printf "\033[1m%s\033[0m\n" "$*"; }
green()  { printf "\033[32m%s\033[0m\n" "$*"; }
yellow() { printf "\033[33m%s\033[0m\n" "$*"; }
red()    { printf "\033[31m%s\033[0m\n" "$*"; }

pause_and_exit() {
    local code=${1:-0}
    echo
    yellow "Press return to close this window…"
    read -r _
    exit "$code"
}

# ---- 1. Toolchain check ----------------------------------------------------
bold "[1/5] Checking host toolchain"
MISSING=()
for cmd in cmake ninja arm-none-eabi-gcc openocd; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        MISSING+=("$cmd")
    fi
done
if [ "${#MISSING[@]}" -gt 0 ]; then
    red "Missing tools: ${MISSING[*]}"
    cat <<'HOWTO'

Install via conda (recommended):
    conda env create -f environment.yml
    conda activate apm32-dev

…or via Homebrew:
    brew tap osx-cross/arm
    brew install --cask gcc-arm-embedded
    brew install openocd cmake ninja
HOWTO
    pause_and_exit 1
fi
green "  arm-none-eabi-gcc: $(arm-none-eabi-gcc -dumpversion)"
green "  openocd:           $(openocd --version 2>&1 | head -1)"
green "  cmake:             $(cmake --version | head -1)"

# ---- 2. Configure + build --------------------------------------------------
bold "[2/5] Building firmware"
if [ ! -f "$BUILD_DIR/build.ninja" ] && [ ! -f "$BUILD_DIR/Makefile" ]; then
    cmake -S app \
          -B "$BUILD_DIR" \
          -G Ninja \
          -DCMAKE_TOOLCHAIN_FILE="$APM32_DIR/cmake/arm-none-eabi.cmake" \
          -DCMAKE_BUILD_TYPE=RelWithDebInfo \
          -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
fi
cmake --build "$BUILD_DIR" --parallel

[ -f "$ELF" ] || { red "Build did not produce $ELF"; pause_and_exit 1; }

# ---- 3. USB probe enumeration ---------------------------------------------
bold "[3/5] Detecting debug probe"
# `system_profiler SPUSBDataType` returns empty on some hosts (sandboxed
# shells, certain dock/hub topologies). Fall back to `ioreg`, which reliably
# enumerates USB devices, so a connected ST-Link isn't missed (which would
# otherwise abort the flash with "no SWD probe detected").
USB_DUMP="$(system_profiler SPUSBDataType 2>/dev/null || true)"
if [ -z "$(printf '%s' "$USB_DUMP" | tr -d '[:space:]')" ]; then
    USB_DUMP="$(ioreg -p IOUSB -l 2>/dev/null || true)"
fi
# ioreg labels an ST-Link as "STM32 STLink" / "STMicroelectronics".
PROBE=""
if grep -qiE "ST-?Link|STMicro" <<<"$USB_DUMP"; then
    PROBE="stlink"
elif grep -qiE "WCH-?Link" <<<"$USB_DUMP"; then
    PROBE="wlink"
elif grep -qiE "CMSIS-DAP|DAPLink|DAP Link|Atmel DAP" <<<"$USB_DUMP"; then
    PROBE="cmsis-dap"
elif grep -qiE "J-?Link|SEGGER" <<<"$USB_DUMP"; then
    PROBE="jlink"
fi

# Only used to suggest a serial monitor at the end (step 5); not a flash path.
UART_PORT="$(/bin/ls /dev/cu.wchusbserial* 2>/dev/null | head -1 || true)"

if [ -z "$PROBE" ]; then
    red "  No SWD debug probe detected (ST-Link / WCH-Link / CMSIS-DAP / J-Link)."
    red "  UART ISP is not usable here (NRST isn't wired to pulse the ROM bootloader)."
    red "  Connect an SWD probe, or flash over CAN once the bootloader is installed"
    red "  (motor_control_apm32/tools/ota_flash.py)."
    pause_and_exit 1
fi
green "  Probe detected: $PROBE"

# ---- 4. Flash --------------------------------------------------------------
bold "[4/5] Flashing"

flash_via_openocd() {
    local iface="$1"
    local cfg="$APM32_DIR/openocd/apm32f103cb.cfg"
    # NRST is NOT routed to this board's 6-pin SWD header, so the usual
    # `program $ELF verify reset exit` (which relies on SRST + connect-under-
    # reset) fails with "timed out waiting for target halted". Drive the reset
    # over the AIRCR register instead: override reset_config/speed, software-
    # reset via SYSRESETREQ, halt, disable SysTick + mask interrupts, then
    # write/verify and AIRCR-reset again to run. The benign "BUG: can't assert
    # SRST" line is expected with reset_config none.
    OPENOCD_INTERFACE="interface/${iface}.cfg" \
        openocd -f "$cfg" \
                -c "reset_config none" \
                -c "adapter speed 480" \
                -c "init" \
                -c "halt" \
                -c "mww 0xE000ED0C 0x05FA0004" \
                -c "sleep 50" \
                -c "halt" \
                -c "mww 0xE000E010 0" \
                -c "reg primask 1" \
                -c "flash write_image erase $ELF" \
                -c "verify_image $ELF" \
                -c "mww 0xE000ED0C 0x05FA0004" \
                -c "sleep 50" \
                -c "shutdown"
}

case "$PROBE" in
    stlink)     flash_via_openocd stlink ;;
    wlink)      flash_via_openocd wlink ;;
    cmsis-dap)  flash_via_openocd cmsis-dap ;;
    jlink)      flash_via_openocd jlink ;;
esac

green "  Flash complete."

# ---- 5. Open a serial monitor ---------------------------------------------
bold "[5/5] Optional serial monitor"
if [ -n "$UART_PORT" ]; then
    yellow "  To watch UART logs, run:"
    echo "    screen $UART_PORT 115200"
    echo "    # or: python3 -m serial.tools.miniterm $UART_PORT 115200"
fi

pause_and_exit 0
