# PuttReal Motor Controller Firmware

Firmware for a single-channel brushed-DC worm-gear motor controller node that
runs closed-loop position control from an **MT6701 absolute magnetic encoder**
and talks to a host / peer nodes over **CAN**.

The production target is the **APM32F103CBT6** board (`DC_motor_slave_apm32/`);
the original ESP32 implementation is kept as the reference design.

## Repository layout

| Path | What it is |
|------|------------|
| `DC_motor_slave_apm32/GPIO_Toggle/` | **APM32F103CB slave firmware** — the active port (`Source/`, `Include/`, vendor `Libraries/`, Keil project, `CMakeLists.txt`). |
| `DC_motor_slave_esp32/`  | Original ESP32-S3 slave firmware — the HAL-based reference the APM32 port was derived from. |
| `ble_master_esp32/`       | ESP32 master / gateway firmware. |
| `TestTooL/`              | Web BLE test page. |
| `cmake/`, `openocd/`, `tools/` | Host toolchain file, OpenOCD board config, and macOS build/flash/monitor helpers. |
| `tests/hil/`             | Hardware-in-the-loop pytest suite (drives the UART debug shell). |
| `docs/`                  | [`DEV_ENV.md`](docs/DEV_ENV.md) (toolchain setup) and [`TESTING.md`](docs/TESTING.md) (HIL guide). |
| `交接规格书.md`           | Handover specification (Chinese). |

## Hardware (APM32F103CB node)

Cortex-M3 @ 72 MHz, 128 KB flash / 20 KB RAM. See the hardware spec
(`APM32_Motor_Controller_HW_Spec_V1.4`) for the full pin map.

| Function | Device | MCU pins |
|----------|--------|----------|
| Motor driver (PH/EN) | DRV8876 | `EN`=PB1 (TIM3_CH4 PWM, 5 kHz), `PH`=PB0, `nSLEEP`=PA7, `nFAULT`=PA6 |
| Current sense | DRV8876 IPROPI → R8 | PA0 / ADC1_IN0 |
| Angle feedback | MT6701 (I²C, software bit-bang) | `SDA`=PB10, `SCL`=PB11 |
| CAN | SIT65HVD230 | `RX`=PA11, `TX`=PA12 |
| Node ID | 4-bit DIP | PB12–PB15 |
| Status LED | — | PB2 |
| Debug UART1 | — | `TX`=PA9, `RX`=PA10 @ 115200 8N1 |

## Firmware features

- **Closed-loop position control** — PD controller + trapezoidal velocity profile
  with velocity feed-forward, using the MT6701 absolute angle. Sub-modes: speed
  (open-loop PWM), position, and time-constrained position.
- **CAN protocol @ 50 kbps** — query / control / config / e-stop command frames
  plus status feedback and calibration-event frames. (50 kbps matches the network —
  see *Notes*.)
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

## Build

Two toolchains are supported; full setup in [`docs/DEV_ENV.md`](docs/DEV_ENV.md).

**GCC + CMake (recommended for CLI/CI):**
```bash
conda env create -f environment.yml && conda activate apm32-dev
./tools/bootstrap_macos.sh          # one-time: arm-none-eabi-gcc, openocd, stm32flash

cmake -S DC_motor_slave_apm32/GPIO_Toggle -B DC_motor_slave_apm32/GPIO_Toggle/build-gcc \
      -G Ninja -DCMAKE_TOOLCHAIN_FILE="$(pwd)/cmake/arm-none-eabi.cmake" \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build DC_motor_slave_apm32/GPIO_Toggle/build-gcc
```

**Keil µVision:** open `DC_motor_slave_apm32/GPIO_Toggle/Project/DC_Motor_APM32.uvprojx`.

## Flash

The macOS helper auto-detects the probe, builds, flashes, and attaches the UART monitor:
```bash
./tools/flash_and_monitor.command          # build-gcc → flash via ST-Link → monitor
```

> **NRST caveat:** the board's 6-pin SWD/UART header does **not** route NRST, so
> OpenOCD's `program` / `reset halt` (and `cmake --build … --target flash`) fail to
> reset-halt into a clean state. `tools/probe_and_flash.command` works around this by
> driving a software reset (`SYSRESETREQ` via AIRCR `0xE000ED0C`) with
> `reset_config none` instead of SRST — the `Error: BUG: can't assert SRST` it logs is
> benign. It detects the ST-Link with `ioreg` (`system_profiler SPUSBDataType` returns
> empty on some hosts/dock topologies). UART ISP via `stm32flash` **cannot** work on
> this header — there is no NRST to pulse the APM32 into its bootloader, so it always
> times out at "Failed to init device". See [`docs/DEV_ENV.md`](docs/DEV_ENV.md).

## Test (hardware-in-the-loop)

Build the test firmware (adds the UART command shell), flash, then run pytest.
Full guide in [`docs/TESTING.md`](docs/TESTING.md).
```bash
cmake -S DC_motor_slave_apm32/GPIO_Toggle -B DC_motor_slave_apm32/GPIO_Toggle/build-test \
      -G Ninja -DCMAKE_TOOLCHAIN_FILE="$(pwd)/cmake/arm-none-eabi.cmake" \
      -DBUILD_TEST_FIRMWARE=ON
cmake --build DC_motor_slave_apm32/GPIO_Toggle/build-test

cd tests/hil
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
