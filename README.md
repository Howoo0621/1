# PuttReal Motor Controller Firmware

Firmware for a single-channel brushed-DC worm-gear motor controller node that
runs closed-loop position control from an **absolute magnetic angle sensor**
(MT6701 or Conntek KTH5502 — selectable at build time, see [*Angle sensor
adapter*](#angle-sensor-adapter)) and talks to a host / peer nodes over **CAN**.

The production target is the **APM32F103CBT6** board (`motor_control_apm32/`);
the **ESP32-C3** acts as the BLE master / gateway (`ble_esp32/`).

This README is the single home for toolchain setup, building, flashing, OTA
operation, and testing. For the full architecture / protocol reference, see
[`docs/esp32c3-apm32f103_firmware_specs.md`](docs/esp32c3-apm32f103_firmware_specs.md).

## Repository layout

| Path | What it is |
|------|------------|
| `motor_control_apm32/app/` | **APM32F103CB slave firmware** — the active port (`Source/`, `Include/`, vendor `Libraries/`, Keil project, `CMakeLists.txt`). |
| `motor_control_apm32/bootloader/` | 16 KB CAN bootloader for firmware-over-CAN updates. |
| `motor_control_apm32/common/` | Shared, HAL-independent OTA protocol (bootloader + host tests). |
| `motor_control_apm32/cmake/`, `motor_control_apm32/openocd/`, `motor_control_apm32/tools/` | Host toolchain file, OpenOCD board config, and macOS build/flash/monitor helpers. |
| `ble_esp32/` | ESP32-C3 master / gateway firmware — see [`ble_esp32/README.md`](ble_esp32/README.md). |
| `hardware/` | Hardware design files for both boards: `motor-control-apm32/` (specs, v1.2 + v1.3 schematics/PCB/Gerber/BOM) and `esp32-c3-mini/` (spec, v1.0 + v1.1 — **v1.1 adds the on-board status LED and the two micro-switch buttons** used by the dual-button controller). |
| `docs/` | [`esp32c3-apm32f103_firmware_specs.md`](docs/esp32c3-apm32f103_firmware_specs.md) — the combined technical reference for **both** MCUs (architecture, memory map, CAN/BLE protocols, OTA protocol, and the bring-up / handover checklist in §26); plus [`FIRMWARE_OVER_CAN.md`](docs/FIRMWARE_OVER_CAN.md) and [`HOST_REPORTING_PROTOCOL.md`](docs/HOST_REPORTING_PROTOCOL.md). |
| `tests/` | **All tests**, grouped by kind — see [`tests/README.md`](tests/README.md). `host/` (C unit tests, no hardware), `integration/` (HIL pytest suites: `hil_motor` + `hil_master` + `hil_system`), `python/` (BLE CLI tool), `web/` (browser test apps), `ios/` (SwiftUI BLE app). |

## Hardware (APM32F103CB node)

Cortex-M3 @ 72 MHz, 128 KB flash / 20 KB RAM. See the hardware spec
(`APM32_Motor_Controller_HW_Spec_V1.2`) for the full pin map.

| Function | Device | MCU pins |
|----------|--------|----------|
| Motor driver (PH/EN) | DRV8876 | `EN`=PB1 (TIM3_CH4 PWM, 5 kHz), `PH`=PB0, `nSLEEP`=PA7, `nFAULT`=PA6 |
| Current sense | DRV8876 IPROPI → R8 (2.2 kΩ), R7 (33 Ω) filter | PA3 / ADC1_IN3 |
| Angle feedback | MT6701 or KTH5502 (hardware I²C2, selectable — see [*Angle sensor adapter*](#angle-sensor-adapter)) | `SCL`=PB10, `SDA`=PB11 |
| CAN | SIT65HVD230 | `RX`=PA11, `TX`=PA12 |
| Node ID | auto-enumerated over CAN by daisy-chain power-on order | — (PB12–PB15 unused) |
| Status LED | — | PB2 |
| Debug UART1 | — | `TX`=PA9, `RX`=PA10 @ 115200 8N1 |

## Hardware (ESP32-C3 gateway, BT controller v1.1)

ESP32-C3-MINI-1-H4 module (RISC-V, 4 MB flash, native USB). Board v1.1
(`hardware/esp32-c3-mini/v1.1/`) adds the on-board status LED and the two
micro-switch buttons. GPIO11–17 are bonded to the module's internal SPI flash
and must not be used. Pin source of truth: `ble_esp32/main/config/board_config.h`.

| Function | Device | GPIO |
|----------|--------|------|
| CAN | SIT65HVD230 | `TX`=IO7, `RX`=IO6 (50 kbps TWAI) |
| Button 1 (ball-return mode) | micro switch, active low | IO3 |
| Button 2 (random-terrain mode) | micro switch, active low | IO10 |
| BOOT button (long-press = bus-wide calibration) | strapping pin, active low | IO9 |
| On-board status LED | WS2816C ×1, driven over SPI | IO0 |
| LED strip 1 (button 1) | WS2812 ×9, RMT | IO4 |
| LED strip 2 (button 2) | WS2812 ×11, RMT | IO5 |
| Host serial | UART0 @ 115200 (via CH340, TX/RX/GND only) | — |

## Firmware features

- **Closed-loop position control** — smooth PI controller (proportional + clamped
  integral, no trajectory profile and no startup kick/ramp) that drives to the
  target in one continuous motion, using the absolute angle from the selected
  sensor. The integral term is bounded by `min_pwm` (the static-friction estimate)
  for anti-windup. Sub-modes: speed (open-loop PWM), position, and time-constrained
  position.
- **CAN protocol @ 50 kbps** — query / control / config / e-stop command frames
  plus status feedback and calibration-event frames. (50 kbps matches the network —
  see *Notes*.)
- **Auto node-ID enumeration** — nodes self-assign a unique CAN id on every power-on
  following the daisy-chain power-on order (PMOS soft-switch cascade): each node
  claims `max-heard + 1` (ENUM probe `0x7E0` / reply `0x7E1`), with a claim-and-defend
  phase (`0x7E2`, chip-UID tie-break) resolving any duplicate ids before finalize.
  A CONFIG frame with `ext_cmd = 0xB1` (`CAN_CONFIG_CMD_RESET_NODE_ID`) forces
  re-enumeration.
- **Auto-calibration** — sweeps to both mechanical end stops, maps raw encoder angle
  → operating window, and persists it to the last flash page (CRC-checked). Runs at
  boot if no valid calibration is stored, and can be **re-triggered over CAN at any
  time**: a CONFIG frame with `ext_cmd = 0xA5` (`CAN_CONFIG_CMD_CALIBRATE`), broadcast
  (`target_id = 0`) to recalibrate every node at once. The ESP32 master issues this on
  a `CALIB` / `{"action":"calibrate"}` host command and relays the per-node
  limit/result event frames back as JSON.
- **Protection** — encoder-angle-frozen stall detection (primary, current-independent,
  all sub-modes): a fast window trips in 500 ms on < 0.1° net progress, in parallel
  with the slower 3 s net-progress check; plus motion-timeout and a current-based
  overcurrent/stall backstop (IPROPI ADC). Startup is excluded to avoid false trips.
  Faults latch and report over CAN.
- **Debug UART** — periodic status logging; an optional line-based command shell for
  HIL testing (`-DBUILD_TEST_FIRMWARE=ON`).
- **Standalone dual-button operation (gateway)** — the two panel buttons run two
  mutually-exclusive modes without any host: button 1 starts/stops the **ball-return**
  step sequence, button 2 the **random-terrain** preset (`mode_fsm` + `motor_cmd` in
  `ble_esp32/`). Each button's WS2812 strip shows the mode state (idle white / running
  breathe / finished triple-blink / error blink; a stall or CAN fault flags the active
  mode as ERROR, next press retries). A ~1.5 s long-press of the BOOT button starts a
  bus-wide calibration (on-board LED blinks amber while it runs).
- **Firmware-over-CAN updates** — a 16 KB second-stage bootloader lets the ESP32 master
  push new application images to any slave over the CAN bus (host → master UART via
  XMODEM-1K → CAN). Calibration is preserved. See the *OTA firmware update over CAN*
  runbook below; architecture and wire protocol in
  [`docs/esp32c3-apm32f103_firmware_specs.md`](docs/esp32c3-apm32f103_firmware_specs.md) §11.
- **Gateway BLE OTA** — the ESP32-C3 itself is field-updatable over BLE from the iOS
  app (dual OTA app partitions with rollback self-check; `OTA_START` handshake on the
  text characteristic `0xFFE2`, stop-and-wait binary transfer on `0xFFE3`).

## Angle sensor adapter

The angle sensor sits behind a small adapter so the board can use different
encoders **without changing the control or calibration code**. Select the fitted
part with one line in `motor_control_apm32/app/Include/board_config.h`:

```c
#define ANGLE_SENSOR  ANGLE_SENSOR_KTH5502   /* or ANGLE_SENSOR_MT6701 */
```

| Layer | File | Responsibility |
|-------|------|----------------|
| Interface | `Include/angle_sensor.h` | API the firmware calls (`AngleSensorReadDeg`, calibration map, error count) |
| Core | `Source/angle_sensor.c` | Sensor-**independent**: raw→calibrated mapping, travel range, read-error counting |
| Backend contract | `Include/angle_sensor_backend.h` | The 5 functions a backend implements (init, read raw count, counts/rev, diagnostics) |
| Backend | `Source/sensor_mt6701.c` | **MT6701** — 14-bit angle via I²C register reads (addr `0x06`) |
| Backend | `Source/sensor_kth5502.c` | **KTH5502** — 16-bit angle via the command protocol (addr `0x6A`) |

Only the selected backend compiles (each is wrapped in `#if ANGLE_SENSOR == …`, so
the others emit no symbols). To add a sensor, drop a new `sensor_<part>.c`
implementing `angle_sensor_backend.h` and give it an `ANGLE_SENSOR_*` id.

**KTH5502 notes.** Fixed I²C address `0x6A` (standard-line model). It needs
**MODE (pin 2) high** and **SENB (pin 8) tied to VDD** for I²C mode — a floating
SENB lets motor-PWM noise deselect the chip. Because a warm (AIRCR/OTA) reset does
not power-cycle the sensor, init sends **EX (exit) before CM (continuous-measure)**
so it never re-enters CM illegally and wedges the bus, and runs a bit-banged I²C
bus-recovery first. Its jitter under motor PWM is larger than the MT6701's, so
calibration uses **net-progress** end-stop detection and
`CALIBRATION_RAW_STABLE_THRESHOLD` scales with sensor resolution.

## Environment setup

The host environment is set up on macOS (Apple Silicon or Intel). Two pieces:
a conda env for the Python/build orchestration, and a native ARM cross toolchain
via Homebrew. Conda-forge does not ship `arm-none-eabi-gcc` / `openocd` /
`stm32flash` for `osx-arm64`, so those come from Homebrew.

```bash
# 1) Conda env — Python helpers, cmake, ninja, pyserial, intelhex
brew install --cask miniforge      # if you don't already have a conda
conda env create -f environment.yml
conda activate apm32-dev

# 2) Native toolchain via Homebrew (one-time, idempotent)
./motor_control_apm32/tools/bootstrap_macos.sh
```

`bootstrap_macos.sh` installs the `gcc-arm-embedded` cask, `openocd`,
`stm32flash`, `libusb`, `hidapi`, and `pkg-config`. Verify:

```bash
arm-none-eabi-gcc --version   # expect 12.x or 13.x
openocd --version             # expect 0.12.0 or newer
```

The APM32F103CB (Cortex-M3, 128 KB flash, 20 KB RAM) is debugged over **SWD with
an ST-Link V2/V3**. The Geehy APM32F103 is register- and pin-compatible with the
STMicroelectronics STM32F103, so upstream OpenOCD's `stm32f1x` flash driver
programs it unmodified (verified with **OpenOCD ≥ 0.12.0**); the board config is
`motor_control_apm32/openocd/apm32f103cb.cfg`.

For the ESP32-C3 master, install the **ESP-IDF 6.0.1** toolchain (see Espressif's
`get-started`); the gateway firmware lives in `ble_esp32/`.

## Build

### APM32F103CB app (GCC + CMake — recommended for CLI/CI)

```bash
conda activate apm32-dev

cmake -S motor_control_apm32/app -B motor_control_apm32/app/build-gcc \
      -G Ninja -DCMAKE_TOOLCHAIN_FILE="$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake" \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build motor_control_apm32/app/build-gcc
```

Options:

- `-DWITH_BOOTLOADER=ON|OFF` — default **ON**, links the app at `0x08004000` to run
  behind the CAN bootloader. `OFF` builds a standalone image linked at `0x08000000`.
- `-DBUILD_TEST_FIRMWARE=ON` — adds the UART command shell for HIL testing.

Artefacts land in `build-gcc/`: `motor_control_apm32.elf` (debug image),
`.hex` (OpenOCD `program` / factory tools), `.bin` (DFU/ISP/OTA), `.map`.

**Keil µVision (legacy):** open `motor_control_apm32/app/Project/DC_Motor_APM32.uvprojx`.

### ESP32-C3 master

```bash
cd ble_esp32
idf.py set-target esp32c3        # first time only
idf.py build
```

Depends on `espressif/led_strip ^3.0.0` (`idf_component.yml`); uses the custom
partition table `ble_esp32/partitions.csv` — dual 1.9 MB OTA app slots
(`ota_0`/`ota_1`) + `otadata` + coredump — required by the gateway's BLE OTA
with rollback (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` in `sdkconfig.defaults`).

## Flash

### APM32 — first-time install (SWD)

The default build links behind the CAN bootloader (`WITH_BOOTLOADER=ON`), so a
fresh board must be initialized once over SWD, flashing **both** images:

```bash
cmake --build motor_control_apm32/app/build-gcc
./motor_control_apm32/tools/flash_bootloader_and_app.command   # bootloader @0x08000000 + app @0x08004000
```

This also writes a `combined_firmware.bin` (16 KB-padded bootloader + app) for
archival. After this one-time step the board accepts all future updates over CAN.

Helper scripts in `motor_control_apm32/tools/`:

- `flash_and_monitor.command` — build, flash via ST-Link, drop into the UART monitor.
- `probe_and_flash.command` — NRST-safe flash (see caveat below).
- `start_openocd.command` — OpenOCD server on `:3333` for headless GDB.
- `monitor_uart.command` — UART1 monitor (Ctrl+] to exit).

For a **standalone** image (`-DWITH_BOOTLOADER=OFF`, links at `0x08000000`),
`flash_and_monitor.command` flashes just the app.

> **NRST caveat.** The production 6-pin SWD/UART header does **not** route NRST, so
> OpenOCD's `program` / `reset halt` (and `cmake --build … --target flash`) fail to
> reset-halt into a clean state. `probe_and_flash.command` works around this by
> driving a software reset (`SYSRESETREQ` via AIRCR `0xE000ED0C`) with
> `reset_config none` instead of SRST — the `Error: BUG: can't assert SRST` it logs
> is benign and OpenOCD still exits 0. It detects the ST-Link with `ioreg`
> (`system_profiler SPUSBDataType` returns empty on some hosts/dock topologies).
> UART ISP via `stm32flash` **cannot** work on this header — there is no NRST to
> pulse the APM32 into its ROM bootloader, so it always times out at
> "Failed to init device".

### ESP32-C3

```bash
cd ble_esp32
idf.py flash monitor
```

> **Download mode (CH340, no auto-reset).** The on-board CH340 exposes only
> TX/RX/GND, so before flashing you must enter download mode **manually**: hold
> **BOOT (IO9)** → tap **RST** → release BOOT. A normal reset afterwards monitors
> the serial output as usual.
>
> **460800 hang.** The macOS WCH driver does a 0-byte read after an esptool flash
> at 460800 (needs a USB replug) — **flash at 115200**. If two CH340 ports appear
> on the bench, pick the newly-appeared one.

## OTA firmware update over CAN (operator runbook)

Update the application on every APM32 board on the CAN bus, driven entirely from
the ESP32-C3 master's USB-serial port — no SWD probe, no opening the enclosure.
The host tool talks to the master over UART; the master reboots each target slave
into its bootloader and relays the image over CAN. For the OTA architecture and
wire protocol, see
[`docs/esp32c3-apm32f103_firmware_specs.md`](docs/esp32c3-apm32f103_firmware_specs.md) §11.

> **Prerequisite — the bootloader must already be installed on each board** (the
> one-time SWD install above). A board shipped without it cannot be flashed over CAN.

### What you need

- ESP32-C3 master powered on the same CAN bus, reachable over USB serial
  (e.g. `/dev/cu.usbserial-XXXX` on macOS, `/dev/ttyUSB0` on Linux), **115200 baud**.
- The APM32 app `.bin`, **built with `WITH_BOOTLOADER=ON`** (linked at `0x08004000`).
  Do **not** send the bootloader image or a standalone (`0x08000000`) image — those
  overwrite the wrong region.
- `motor_control_apm32/tools/ota_flash.py` (needs `pyserial`; `conda activate apm32-dev`).

Keep the bus, master, and slaves powered for the whole session. Find the port with
`ls /dev/cu.usbserial-* /dev/cu.wchusbserial*` (macOS) or
`ls /dev/ttyUSB* /dev/ttyACM*` (Linux).

### Node ids

Each slave has a CAN node id in the range **`1 … MOTOR_TOTAL_COUNT` (6)**, assigned
by daisy-chain enumeration on every power-on (a contiguous run matching the physical
chain order). The flasher targets one node at a time with `--node`. There is no
"list nodes" command — trigger a query/calibration and count distinct `id` fields,
or know your rack size. Targeting an id that is not on the bus yields a harmless
`{"ota":"error","msg":"target did not enter bootloader"}`.

### Flash one board first, then the rest

Always validate the chain on a single board before looping:

```bash
conda activate apm32-dev

motor_control_apm32/tools/ota_flash.py \
    --port /dev/cu.usbserial-XXXX \
    --node 1 \
    motor_control_apm32/app/build-gcc/motor_control_apm32.bin
```

The tool prints `-> OTA,<node>,<size>,<crc32hex>`, streams the image over XMODEM-1K,
then relays the master result. **Success is `{"ota":"done","id":<n>}`** for that node;
the board reboots into the new app (no power-cycle needed). `ota_flash.py` exits
non-zero only on a UART/XMODEM failure, so always confirm you saw a matching
`"ota":"done"` — a node may reject a bad image while the tool still exits 0.

Once verified, loop over all node ids (one at a time — the master services updates
synchronously, never concurrently):

```bash
PORT=/dev/cu.usbserial-XXXX
IMAGE=motor_control_apm32/app/build-gcc/motor_control_apm32.bin
for n in 1 2 3 4 5 6; do          # adjust to the ids on your bus
  echo "==================== node $n ===================="
  motor_control_apm32/tools/ota_flash.py --port "$PORT" --node "$n" "$IMAGE"
done
```

Afterwards, scroll back and confirm one `"ota":"done"` per node; re-flash any node
that printed `"ota":"error"` or never reached `done` (it stays in the bootloader and
keeps answering `PING`, so a retry recovers it — no SWD needed). The 1 KB calibration
page (`0x0801FC00`) is never erased, so the encoder calibration survives a re-flash.

### Risk notes

- **Bench nodes are flashed over SWD** with `flash_bootloader_and_app.command`; OTA
  over CAN is for fielded boards that already have the bootloader.
- **Updating the bootloader too (stage B) carries a brick risk.** The whole firmware
  can be pushed over CAN by passing both halves
  (`--app … --bootloader motor_control_apm32/bootloader/build-gcc/dc_motor_bootloader.bin`),
  but a **power loss while the boot region is being written** bricks the node
  (SWD recovery only). Keep power stable, don't power-cycle a node mid bootloader
  phase, and test on a sacrificial board first — stage B is not yet hardware-validated.

## Test (hardware-in-the-loop)

Build the test firmware (adds the UART command shell), flash, then run pytest:

```bash
conda activate apm32-dev
cmake -S motor_control_apm32/app -B motor_control_apm32/app/build-test \
      -G Ninja -DCMAKE_TOOLCHAIN_FILE="$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake" \
      -DBUILD_TEST_FIRMWARE=ON
cmake --build motor_control_apm32/app/build-test
cmake --build motor_control_apm32/app/build-test --target flash
```

Keep production builds in `build-gcc/` and test builds in `build-test/` so the test
image is never flashed to a shipping unit. Then:

```bash
pip install -r tests/requirements.txt
cd tests/integration/hil_motor

pytest . -m "smoke or can or motion"   # motion drives the motor
pytest . -s -m manual                  # interactive stall test (hold the rotor)
pytest -s                              # everything

# Override the serial port if autodetect picks the wrong one:
APM32_PORT=/dev/cu.wchusbserial5B7E0078091 pytest
```

Markers: `smoke`, `can`, `motion`, `trapezoid`, `calib`, `current`, `stall`,
`timeout_fault`, and `manual` (interactive — you manipulate the shaft). The
`hil_motor` (slave) and `hil_master` (master) single-board suites are collected by a
bare `pytest`; the dual-board `hil_system` suite (L3 integration + L4 acceptance)
must be run explicitly with `pytest hil_system`.

### Manual bench testing (UART command shell)

The test firmware (`-DBUILD_TEST_FIRMWARE=ON`) adds a line-based command shell on
UART1 (PA9/PA10 @ **115200 8N1**) that drives the node directly — no CAN bus or
gateway needed. This is the quickest way to bring up a board on the bench (verify
the sensor, calibrate, and exercise the PI position loop by hand). For a bench
board driven over SWD, build it **standalone** so it runs without the bootloader:

```bash
cmake -S motor_control_apm32/app -B motor_control_apm32/app/build-test -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE="$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake" \
      -DBUILD_TEST_FIRMWARE=ON -DWITH_BOOTLOADER=OFF
cmake --build motor_control_apm32/app/build-test
BUILD_DIR=app/build-test ./motor_control_apm32/tools/probe_and_flash.command
```

Talk to it with any serial terminal (`screen /dev/cu.wchusbserial* 115200`, or
`python -m serial.tools.miniterm … 115200`). The wire protocol is ASCII lines
terminated by `\n` (CR ignored); every reply is prefixed `[TS] `.

| Command | Action |
|---------|--------|
| `PING` | health check → `[TS] PONG` |
| `STATUS` | one-line key=value dump (see fields below) |
| `MOVE <angle_x100>` | position command to `angle_x100/100` degrees (e.g. `MOVE 3000` → 30.00°) |
| `MOVE_SPEED <angle_x100> <pwm>` | as `MOVE` with a custom speed/PWM limit |
| `STOP` / `CAN_ESTOP` | emergency-stop the motor |
| `CALIB` | run the end-stop calibration sweep |
| `FAULT_CLR` | clear a latched fault |
| `CAN_QUERY` | dispatch a QUERY frame |
| `CAN_CTRL <angle_x100> <value>` | simulate a raw CAN control frame |
| `CAN_CFG <ext_hex> <pwm> <to_s> <rep_s>` | simulate a CONFIG frame (e.g. set `min_pwm`) |
| `ID` | show the assigned node id |
| `RESET` | software reset (AIRCR) |
| `HELP` | list commands |

Key `STATUS` fields: `angle_x100` (calibrated angle ×100), `raw` (raw sensor
degrees), `calib_ok` (1 = calibration valid), `sensor_err` (encoder read-error
count — **0 = healthy**), `pwm`/`current_ma` (motor drive), `fault`/`stall`/
`over`/`timeout` (protection flags).

Typical bring-up flow:

```
PING                     # -> [TS] PONG
STATUS                   # confirm sensor_err=0 and a live, changing raw angle
CALIB                    # sweeps to both stops; poll STATUS until calib_ok=1
MOVE 0                   # drive to the low end
MOVE 7000                # drive to ~70° — watch angle_x100 track smoothly
STATUS                   # confirm status=ARRIVED, no fault
```

> The shell dispatches motion through the same `ProcessCanCommand` path as a real
> CAN frame, so it exercises the production control/calibration/protection code —
> only the transport differs.

Host-side C unit tests (no hardware, CI-safe): `tests/host/ble` (BLE/enum/lightshow/
OTA-bridge logic) and `tests/host/motor` (OTA protocol, sensor-error, stall-recovery).
See [`tests/README.md`](tests/README.md) for the full layout.

## Notes

- **CAN runs at 50 kbps** to match the ESP32 master/network
  (`TWAI_TIMING_CONFIG_50KBITS`). The hardware spec's "500 kbps default" is a
  capability note, not the firmware setting.
- **Current-based stall protection is marginal on this motor** — its running current
  overlaps its ~0.7–0.8 A stall current, so the encoder-angle-frozen stall is the
  primary protection. Current limits are kept at the spec values (1.0 A / 0.8 A) as a
  coarse backstop.

See [`CHANGELOG.md`](CHANGELOG.md) for the change history.

---

Full technical / architecture / protocol reference (both MCUs):
[`docs/esp32c3-apm32f103_firmware_specs.md`](docs/esp32c3-apm32f103_firmware_specs.md).
