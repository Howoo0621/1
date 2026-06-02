# PuttReal Motor Controller Firmware

Firmware for a single-channel brushed-DC worm-gear motor controller node that
runs closed-loop position control from an **MT6701 absolute magnetic encoder**
and talks to a host / peer nodes over **CAN**.

The production target is the **APM32F103CBT6** board (`motor_control_apm32/`);
the **ESP32-C3** acts as the BLE master / gateway (`ble_esp32/`).

## Repository layout

| Path | What it is |
|------|------------|
| `motor_control_apm32/GPIO_Toggle/` | **APM32F103CB slave firmware** — the active port (`Source/`, `Include/`, vendor `Libraries/`, Keil project, `CMakeLists.txt`). |
| `motor_control_apm32/bootloader/` | 16 KB CAN bootloader for firmware-over-CAN updates. |
| `motor_control_apm32/common/` | Shared, HAL-independent OTA protocol (bootloader + host tests). |
| `motor_control_apm32/cmake/`, `motor_control_apm32/openocd/`, `motor_control_apm32/tools/` | Host toolchain file, OpenOCD board config, and macOS build/flash/monitor helpers. |
| `motor_control_apm32/tests/hil/`, `motor_control_apm32/tests/host_ota/` | APM32 hardware-in-the-loop pytest suite (drives the UART debug shell) and the host-side OTA protocol unit tests. |
| `motor_control_apm32/docs/` | [`DEV_ENV.md`](motor_control_apm32/docs/DEV_ENV.md) (toolchain setup), [`TESTING.md`](motor_control_apm32/docs/TESTING.md) (HIL guide), [`FIRMWARE_OVER_CAN.md`](motor_control_apm32/docs/FIRMWARE_OVER_CAN.md) (OTA architecture), [`FLASHING_ALL_BOARDS_OVER_CAN.md`](motor_control_apm32/docs/FLASHING_ALL_BOARDS_OVER_CAN.md) (OTA operator runbook). |
| `ble_esp32/` | ESP32-C3 master / gateway firmware. |
| `tests/hil_master/` | Hardware-in-the-loop tests for the ESP32 master. |
| `TestTool/` | Web BLE test page. |
| `交接规格书.md` | Handover specification (Chinese). |

## Hardware (APM32F103CB node)

Cortex-M3 @ 72 MHz, 128 KB flash / 20 KB RAM. See the hardware spec
(`APM32_Motor_Controller_HW_Spec_V1.4`) for the full pin map.

| Function | Device | MCU pins |
|----------|--------|----------|
| Motor driver (PH/EN) | DRV8876 | `EN`=PB1 (TIM3_CH4 PWM, 5 kHz), `PH`=PB0, `nSLEEP`=PA7, `nFAULT`=PA6 |
| Current sense | DRV8876 IPROPI → R8 | PA0 / ADC1_IN0 |
| Angle feedback | MT6701 (I²C, software bit-bang) | `SDA`=PB10, `SCL`=PB11 |
| CAN | SIT65HVD230 | `RX`=PA11, `TX`=PA12 |
| Node ID | auto-enumerated over CAN by daisy-chain power-on order, persisted to flash | — (PB12–PB15 unused) |
| Status LED | — | PB2 |
| Debug UART1 | — | `TX`=PA9, `RX`=PA10 @ 115200 8N1 |

## Firmware features

- **Closed-loop position control** — PD controller + trapezoidal velocity profile
  with velocity feed-forward, using the MT6701 absolute angle. Sub-modes: speed
  (open-loop PWM), position, and time-constrained position.
- **CAN protocol @ 50 kbps** — query / control / config / e-stop command frames
  plus status feedback and calibration-event frames. (50 kbps matches the network —
  see *Notes*.)
- **Auto node-ID enumeration** — nodes self-assign a unique CAN id on first boot
  following the daisy-chain power-on order (PMOS soft-switch cascade): each node
  claims the next id after the highest already on the bus (ENUM probe `0x7E0` /
  reply `0x7E1`) and persists it to flash. A CONFIG frame with `ext_cmd = 0xB1`
  (`CAN_CONFIG_CMD_RESET_NODE_ID`) clears it to re-enumerate.
- **Auto-calibration** — sweeps to both mechanical end stops, maps raw encoder angle
  → operating window, and persists it to the last flash page (CRC-checked). Runs at
  boot if no valid calibration is stored, and can be **re-triggered over CAN at any
  time**: a CONFIG frame with `ext_cmd = 0xA5` (`CAN_CONFIG_CMD_CALIBRATE`), broadcast
  (`target_id = 0`) to recalibrate every node at once. The ESP32 master issues this on
  a `CALIB` / `{"action":"calibrate"}` host command and relays the per-node
  limit/result event frames back as JSON.
- **Protection** — encoder-angle-frozen stall + motion-timeout (primary), plus a
  current-based overcurrent/stall backstop (IPROPI ADC). Faults latch and report over CAN.
- **Debug UART** — periodic status logging; an optional line-based command shell for
  HIL testing (`-DBUILD_TEST_FIRMWARE=ON`).
- **Firmware-over-CAN updates** — a 16 KB second-stage bootloader lets the ESP32 master
  push new application images to any slave over the CAN bus (host → master UART via
  XMODEM-1K → CAN). Calibration is preserved. Architecture:
  [`FIRMWARE_OVER_CAN.md`](motor_control_apm32/docs/FIRMWARE_OVER_CAN.md); operator
  runbook for flashing one board or the whole bus:
  [`FLASHING_ALL_BOARDS_OVER_CAN.md`](motor_control_apm32/docs/FLASHING_ALL_BOARDS_OVER_CAN.md).

## Build

Two toolchains are supported; full setup in [`motor_control_apm32/docs/DEV_ENV.md`](motor_control_apm32/docs/DEV_ENV.md).

**GCC + CMake (recommended for CLI/CI):**
```bash
conda env create -f environment.yml && conda activate apm32-dev
./motor_control_apm32/tools/bootstrap_macos.sh          # one-time: arm-none-eabi-gcc, openocd, stm32flash

cmake -S motor_control_apm32/GPIO_Toggle -B motor_control_apm32/GPIO_Toggle/build-gcc \
      -G Ninja -DCMAKE_TOOLCHAIN_FILE="$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake" \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build motor_control_apm32/GPIO_Toggle/build-gcc
```

**Keil µVision:** open `motor_control_apm32/GPIO_Toggle/Project/DC_Motor_APM32.uvprojx`.

## Flash

The default build links the app at `0x08004000` to run behind the CAN bootloader
(`WITH_BOOTLOADER=ON`). First-time install flashes **both** images over SWD:
```bash
./motor_control_apm32/tools/flash_bootloader_and_app.command   # bootloader @0x08000000 + app @0x08004000
```
After that, the app can be updated in the field over CAN, one board at a time or
across the whole bus — see the operator runbook
[`motor_control_apm32/docs/FLASHING_ALL_BOARDS_OVER_CAN.md`](motor_control_apm32/docs/FLASHING_ALL_BOARDS_OVER_CAN.md)
(architecture in [`FIRMWARE_OVER_CAN.md`](motor_control_apm32/docs/FIRMWARE_OVER_CAN.md)).

For a **standalone** image (no bootloader, links at `0x08000000`), build with
`-DWITH_BOOTLOADER=OFF`; then the all-in-one helper flashes just the app:
```bash
./motor_control_apm32/tools/flash_and_monitor.command          # build-gcc → flash via ST-Link → monitor
```

> **NRST caveat:** the board's 6-pin SWD/UART header does **not** route NRST, so
> OpenOCD's `program` / `reset halt` (and `cmake --build … --target flash`) fail to
> reset-halt into a clean state. `motor_control_apm32/tools/probe_and_flash.command` works around this by
> driving a software reset (`SYSRESETREQ` via AIRCR `0xE000ED0C`) with
> `reset_config none` instead of SRST — the `Error: BUG: can't assert SRST` it logs is
> benign. It detects the ST-Link with `ioreg` (`system_profiler SPUSBDataType` returns
> empty on some hosts/dock topologies). UART ISP via `stm32flash` **cannot** work on
> this header — there is no NRST to pulse the APM32 into its bootloader, so it always
> times out at "Failed to init device". See [`motor_control_apm32/docs/DEV_ENV.md`](motor_control_apm32/docs/DEV_ENV.md).

## Test (hardware-in-the-loop)

Build the test firmware (adds the UART command shell), flash, then run pytest.
Full guide in [`motor_control_apm32/docs/TESTING.md`](motor_control_apm32/docs/TESTING.md).
```bash
cmake -S motor_control_apm32/GPIO_Toggle -B motor_control_apm32/GPIO_Toggle/build-test \
      -G Ninja -DCMAKE_TOOLCHAIN_FILE="$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake" \
      -DBUILD_TEST_FIRMWARE=ON
cmake --build motor_control_apm32/GPIO_Toggle/build-test

cd motor_control_apm32/tests/hil
APM32_PORT=/dev/cu.wchusbserial* pytest -m "smoke or can or motion"   # motion moves the motor
pytest -s -m manual                                                   # interactive stall test
```

## Notes

- **CAN runs at 50 kbps** to match the ESP32 master/network
  (`TWAI_TIMING_CONFIG_50KBITS`). The hardware spec's "500 kbps default" is a
  capability note, not the firmware setting.
- **Current-based stall protection is marginal on this motor** — its running current
  overlaps its ~0.7–0.8 A stall current, so the encoder-angle-frozen stall is the
  primary protection. Current limits are kept at the spec values (1.0 A / 0.8 A) as a
  coarse backstop.

See [`CHANGELOG.md`](CHANGELOG.md) for the change history.
