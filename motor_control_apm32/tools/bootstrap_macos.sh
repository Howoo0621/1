#!/usr/bin/env bash
# Install the native macOS toolchain that conda-forge does not ship on
# osx-arm64: arm-none-eabi-gcc, openocd, stm32flash, and the USB libraries
# they depend on. Idempotent — safe to re-run.

set -euo pipefail

bold()   { printf "\033[1m%s\033[0m\n" "$*"; }
green()  { printf "\033[32m%s\033[0m\n" "$*"; }
yellow() { printf "\033[33m%s\033[0m\n" "$*"; }
red()    { printf "\033[31m%s\033[0m\n" "$*"; }

if [[ "$(uname -s)" != "Darwin" ]]; then
    red "This bootstrap is macOS-specific. Skipping on $(uname -s)."
    exit 0
fi

if ! command -v brew >/dev/null 2>&1; then
    red "Homebrew is required. Install from https://brew.sh and re-run."
    exit 1
fi

bold "[1/3] Updating Homebrew"
brew update --quiet || true

bold "[2/3] Installing ARM toolchain"
# The cask provides arm-none-eabi-gcc/gdb/binutils + newlib in one shot.
if ! command -v arm-none-eabi-gcc >/dev/null 2>&1; then
    if brew list --cask gcc-arm-embedded >/dev/null 2>&1; then
        green "  gcc-arm-embedded cask already installed but binary not on PATH."
    else
        brew install --cask gcc-arm-embedded
    fi
fi

# Re-check after install.
if ! command -v arm-none-eabi-gcc >/dev/null 2>&1; then
    yellow "  arm-none-eabi-gcc not on PATH after install."
    yellow "  Typical fix: open a new terminal so /Applications/ARM/bin (or /opt/homebrew/bin) is picked up."
fi
green "  arm-none-eabi-gcc: $(arm-none-eabi-gcc -dumpversion 2>/dev/null || echo 'not on PATH yet')"

bold "[3/3] Installing flash / debug tools"
brew install openocd stm32flash libusb hidapi pkg-config

green "OpenOCD: $(openocd --version 2>&1 | head -1)"
green "stm32flash: $(stm32flash 2>&1 | head -1)"

cat <<'NEXT'

Next steps:
  1. Activate the conda env if you haven't:    conda activate apm32-dev
  2. Configure and build the firmware:         see docs/DEV_ENV.md §3
  3. Flash:                                    ./motor_control_apm32/tools/probe_and_flash.command
NEXT
