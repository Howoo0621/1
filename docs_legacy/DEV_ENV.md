# APM32F103 Development Environment (macOS)

This guide bootstraps a GCC + OpenOCD + CMake toolchain for the
`motor_control_apm32/app` firmware on macOS (Apple Silicon or
Intel). The target MCU is **APM32F103CB** (Cortex‑M3, 128 KB flash,
20 KB RAM), debugged over SWD with an **ST‑Link V2/V3**.

The Geehy APM32F103 is register‑ and pin‑compatible with the
STMicroelectronics STM32F103, so upstream OpenOCD's `stm32f1x` flash
driver programs it without modification (verified with OpenOCD ≥ 0.12.0).
See *AN102 APM32F103 ↔ STM32F103 Compatibility* from Geehy
Semiconductor for the authoritative compatibility statement.

## 1. Layout added by this environment

```
motor_control_apm32/cmake/arm-none-eabi.cmake             # cross-compile toolchain file
motor_control_apm32/openocd/apm32f103cb.cfg               # SWD + stm32f1x flash driver config
environment.yml                        # conda env: gcc-arm-embedded + openocd + cmake
.vscode/                              # build/debug tasks (cortex-debug)
motor_control_apm32/app/
    CMakeLists.txt                    # firmware build + flash/erase/gdb targets
```

## 2. One‑time install

Conda‑forge does **not** ship `arm-none-eabi-gcc` / `openocd` / `stm32flash`
for `osx-arm64`. Install plan:

* Conda — Python helpers, `cmake`, `ninja`, `pyserial`, `intelhex`.
* Homebrew — native ARM cross toolchain, OpenOCD, `stm32flash`, USB libs.

```bash
# 1) Conda env (host build orchestration)
brew install --cask miniforge      # if you don't already have a conda
conda env create -f environment.yml
conda activate apm32-dev

# 2) Native toolchain via Homebrew (one-time, idempotent)
./motor_control_apm32/tools/bootstrap_macos.sh
```

`bootstrap_macos.sh` installs the `gcc-arm-embedded` cask, `openocd`,
`stm32flash`, `libusb`, `hidapi`, and `pkg-config`.

Verify:

```bash
arm-none-eabi-gcc --version   # expect 12.x or 13.x
openocd --version             # expect 0.12.0 or newer
```

## 3. Build

From the repository root, with the env active:

```bash
cmake -S motor_control_apm32/app \
      -B motor_control_apm32/app/build-gcc \
      -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE="$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake" \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON

cmake --build motor_control_apm32/app/build-gcc --parallel
```

Build artefacts land in `build-gcc/`:

| File | Purpose |
|---|---|
| `motor_control_apm32.elf` | debug image (load via GDB / cortex‑debug) |
| `motor_control_apm32.hex` | Intel HEX (OpenOCD `program`, factory tools) |
| `motor_control_apm32.bin` | raw binary (DFU, ISP) |
| `motor_control_apm32.map` | linker map for RAM/flash usage review |

The build prints flash/RAM consumption via `arm-none-eabi-size`. The
APM32F103CB budget is **128 KB flash / 20 KB RAM**.

## 4. Flash and debug — SWD + UART1 together

The firmware uses two independent host interfaces:

| Channel | On the MCU | On the host | Purpose |
|---|---|---|---|
| **SWD** | `SWDIO` (PA13), `SWCLK` (PA14), `NRST` | ST‑Link USB (`/dev/cu.usbmodem*`) | Flash, breakpoints, single‑step, register/memory access |
| **UART1** | `PA9` (TX), `PA10` (RX), 115200 8N1 | WCH USB‑UART (`/dev/cu.wchusbserial*`) | Boot banner, periodic debug prints, optional command input |

Wire both at the same time. Shared ground is mandatory; share **only one**
power source for the target (USB‑UART bridge OR ST‑Link, not both).

> **NRST is not routed on the production 6‑pin SWD/UART header.** SWDIO/SWCLK
> are enough to flash and debug, but OpenOCD cannot assert a hardware reset, so
> `program` / `reset halt` and `--target flash` fail to reset‑halt into a clean
> state. `motor_control_apm32/tools/probe_and_flash.command` works around this by driving a software
> reset (`SYSRESETREQ` via AIRCR `0xE000ED0C`) with `reset_config none` — see
> §5. The `NRST` line in the diagram below applies only if your board breaks it
> out; otherwise leave it unconnected.

```
ST‑Link V2          APM32F103CB        WCH USB‑UART
─────────           ───────────        ─────────────
SWDIO  ────────────► PA13 SWDIO
SWCLK  ────────────► PA14 SWCLK
NRST   ────────────► NRST
GND    ──────┬─────► GND  ◄────────┬── GND
                    PA9  USART1_TX ───► RX
                    PA10 USART1_RX ◄─── TX
3V3 (opt) ──► VDD (if board not otherwise powered)
```

### Command‑line workflow

```bash
# All-in-one (recommended) — build, flash via SWD, drop into UART monitor.
# Auto-detects the ST-Link (via `ioreg`) and uses the software-reset flash path:
./motor_control_apm32/tools/flash_and_monitor.command

# Or one step at a time:
./motor_control_apm32/tools/probe_and_flash.command                 # NRST-safe flash (see NRST note above)
./motor_control_apm32/tools/monitor_uart.command                    # Ctrl+] to exit
# Note: `cmake --build … --target flash` uses OpenOCD `program … reset` and FAILS on
# boards without NRST wired — use probe_and_flash.command instead.

# Headless interactive GDB (two terminals):
./motor_control_apm32/tools/start_openocd.command                   # terminal A: server on :3333
arm-none-eabi-gdb motor_control_apm32/app/build-gcc/motor_control_apm32.elf \
    -ex 'target extended-remote :3333' \
    -ex 'monitor reset halt'                    # terminal B
```

Auxiliary CMake targets (`erase`, `reset`, `gdb`) are still available:

```bash
cmake --build motor_control_apm32/app/build-gcc --target erase
cmake --build motor_control_apm32/app/build-gcc --target reset
cmake --build motor_control_apm32/app/build-gcc --target gdb
```

To switch probes, export `OPENOCD_INTERFACE` before invoking OpenOCD:

```bash
OPENOCD_INTERFACE=interface/cmsis-dap.cfg \
  cmake --build .../build-gcc --target flash
```

### VS Code workflow (recommended for daily work)

Install: `ms-vscode.cpptools`, `ms-vscode.cmake-tools`, `marus25.cortex-debug`.

* `⇧⌘P` → **Tasks: Run Task** → **APM32: Build** (or `⇧⌘B`).
* `Run and Debug` → **APM32F103: SWD debug (OpenOCD + ST‑Link)**
  builds, flashes, halts at `main`, opens GDB.
* In parallel: `⇧⌘P` → **Tasks: Run Task** → **APM32: Monitor UART1**
  opens a dedicated terminal panel streaming `PA9` output. Both run
  side‑by‑side; UART updates live as you step through code.
* One‑shot iteration without entering the debugger:
  **Tasks: Run Task** → **APM32: Flash + Monitor**.

## 5. Troubleshooting

| Symptom | Likely cause / fix |
|---|---|
| `Error: open failed` on `openocd` | ST‑Link not enumerated. Unplug/replug, check `ioreg -p IOUSB -l \| grep -i stlink` (`system_profiler SPUSBDataType` returns empty on some hosts/dock topologies). |
| `No SWD debug probe detected` (probe_and_flash) | The probe wasn't enumerated (sandboxed shell, hub topology, or unplugged). `probe_and_flash.command` aborts here — it no longer falls back to UART ISP, which **cannot work** on this board (NRST isn't wired to pulse the ROM bootloader). Replug the ST-Link / check `ioreg -p IOUSB -l \| grep -i stlink`, or flash over CAN (`ota_flash.py`). |
| `timed out waiting for target halted` / `Error: BUG: can't assert SRST` | NRST not routed — OpenOCD can't reset-halt. Use `probe_and_flash.command` (software reset via AIRCR). The `BUG: can't assert SRST` line itself is benign and OpenOCD still exits 0. |
| Board silent, `mdw 0x08000000` = `0xffffffff` | Flash page 0 erased → invalid reset vector → instant HardFault (`pc=0xfffffffe`). Just re-flash; a healthy vector table reads `0x20005000 0x08004ae1`. Stored calibration in the last flash page survives. |
| `wrong device, expected …` | OpenOCD checks IDCODE. The APM32F103 reports the STM32F103 IDCODE; if you see a mismatch on a clone probe, set `CPUTAPID 0x1ba01477` explicitly. |
| Map shows `region 'FLASH' overflowed` | Switch to `-DCMAKE_BUILD_TYPE=MinSizeRel`, or move strings to `__attribute__((section(".rodata")))`. |
| IntelliSense red squigglies | Rebuild after `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`; reload VS Code C/C++ extension. |

## 6. References

- Geehy Semiconductor, *APM32F103xCxDxE Datasheet*, rev 1.5.
- Geehy Semiconductor, *AN102: APM32F103 and STM32F103 Software/Hardware Compatibility*.
- OpenOCD project, *User Guide §STM32F1x flash driver*, openocd.org/doc/html.
- ARM, *Cortex‑M3 Devices Generic User Guide* (DUI 0552A).
- GNU Arm Embedded Toolchain release notes, arm.com/developer.
