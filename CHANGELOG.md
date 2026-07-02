# Changelog

All notable changes to the APM32F103CB motor-slave firmware
(`motor_control_apm32/`) are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

### Added
- **Firmware-over-CAN updates (CAN bootloader).** A 16 KB second-stage bootloader
  at `0x08000000` receives a new application image over CAN and writes it to the
  app region at `0x08004000`; the 1 KB calibration page is preserved. The ESP32-C3
  master accepts an `OTA,<node>,<size>,<crc32hex>` command + an XMODEM-1K transfer
  over its UART and relays the image to the target node over CAN.
  - Shared, host-tested protocol state machine (`motor_control_apm32/common/ota_protocol.*`,
    CRC-32 `0xEDB88320`); `tests/host_ota` covers clean/unaligned transfers,
    dropped-frame recovery, duplicates, oversize, and bad-CRC (16/16).
  - App now links at `0x08004000`, sets `SCB->VTOR`, and handles a
    reboot-into-bootloader CAN command (CONFIG `ext_cmd = 0xB0`, via a BKP_DR1
    magic that survives the soft reset). New CMake option `WITH_BOOTLOADER`
    (default ON; OFF restores the standalone `0x08000000` image).
  - Tooling: `tools/ota_flash.py` (host XMODEM-1K sender) and
    `tools/flash_bootloader_and_app.command` (one-shot SWD install). See
    `docs/esp32c3-apm32f103_firmware_specs.md` §11 (architecture) and `README.md` (operator runbook).
  - Not yet hardware-validated end-to-end in this dev environment (no CAN
    interface on the build host; master not flashable here). Builds + host tests
    pass; validate the boot→app jump and a real transfer on hardware.

### Fixed
- **`tools/probe_and_flash.command` now flashes reliably over the ST-Link.** Two
  bugs were making `./tools/flash_and_monitor.command` fall into a dead UART-ISP
  path that always timed out (`Failed to init device, timeout`):
  - Probe detection used `system_profiler SPUSBDataType`, which returns empty on
    some hosts/dock topologies, so the connected ST-Link was never seen. It now
    falls back to `ioreg -p IOUSB -l`.
  - The OpenOCD path used `program … reset`, which can't reset-halt because NRST
    isn't routed to the 6-pin header. It now uses a software reset (`SYSRESETREQ`
    via AIRCR `0xE000ED0C`, `reset_config none`).
  UART ISP via `stm32flash` is documented as non-functional on this header (no NRST).

### Repo hygiene
- Added a root `.gitignore` and untracked committed build output: the ESP-IDF
  master `build/`, the slave `build-gcc/` / `build-test/` trees, `__pycache__/`,
  `.pytest_cache/`, `.DS_Store`, and `sdkconfig.old`.

### Notes
- CAN-triggered recalibration (CONFIG frame `ext_cmd = 0xA5`, broadcast to all
  nodes) was confirmed present in production on both the APM32 slave
  (`ProcessCanCommand`) and the ESP32 master (`gateway.c` `CALIB` /
  `{"action":"calibrate"}`), and verified end-to-end on hardware.

## [1.0.0] - 2026-06-01

First reviewed and hardware-validated APM32 port. Verified on real hardware
(ST-Link + UART HIL): smoke 3/3, CAN + motion 15/15 (closed-loop PID reached
every target across the operating window), stall protection confirmed.

### Added
- **Current-based protection** wired into the control loop: overcurrent
  (≥1.0 A / 200 ms) and stall (≥0.8 A with the encoder angle frozen / 500 ms),
  read from the DRV8876 IPROPI line via ADC1. New `motor_ctrl_force_fault()`
  latches the fault, stops the motor, and reports over CAN. Skipped during
  calibration.
- **Boot-time auto-calibration** — runs the end-stop limit sweep at startup when
  no valid calibration is stored in flash (mirrors the ESP32 `load_or_run` flow);
  a stored calibration is preserved across re-flashes.
- **Per-node startup stagger** (`MY_MOTOR_ID × 10 ms`) so identical daisy-chained
  nodes don't power up onto the bus simultaneously.
- **GCC + CMake build** (`cmake/arm-none-eabi.cmake`, `CMakeLists.txt`) alongside
  the existing Keil project, plus `flash`/`erase`/`reset`/`gdb` targets.
- **OpenOCD board config** (`openocd/apm32f103cb.cfg`) with the Geehy IDCODE
  override (`0x2ba01477`) and a software-reset flash path for boards without NRST wired.
- **Hardware-in-the-loop test suite** (`tests/hil/`, pytest over UART) and an
  optional UART command shell (`test_shell.c`, compiled only with
  `-DBUILD_TEST_FIRMWARE=ON`) with interrupt-driven RX.
- Documentation: `README.md` (setup/build/flash/test), `docs/esp32c3-apm32f103_firmware_specs.md` (technical reference).

### Fixed
- **ADC current conversion was off by ×1000** — `AdcServiceReadMotorCurrentMilliAmp()`
  returned the IPROPI mirror current (~1.5 mA full-scale) instead of the motor
  current (~1500 mA), so the current thresholds were unreachable.
- **ADC clock out of spec** — was running at the default PCLK2/2 = 36 MHz (>14 MHz
  max); set to PCLK2/6 = 12 MHz and added the proper reset→start calibration sequence.
- **Uptime ran 10× slow** — `SystemStateTickMs()` advanced uptime by 1 ms per ~10 ms
  control loop; uptime is now sourced from the 1 kHz SysTick.
- **Misleading CAN RX interrupt enable** — `CanServiceInit()` enabled `CAN_INT_F0MP`
  with no ISR and the NVIC line disabled (RX is polled); removed.
- **UART shell dropped bytes** on multi-byte command bursts (10 ms polling, no RX
  FIFO); RX is now interrupt-driven with a ring buffer.

### Changed
- Documented that **CAN runs at 50 kbps** (matches the ESP32 master/network), not the
  hardware spec's "500 kbps default".
- Current-protection thresholds kept at the spec values (1.0 A / 0.8 A) with rationale:
  on this worm motor the running current overlaps the ~0.7–0.8 A stall current, so the
  current path is a coarse backstop and the **encoder-angle-frozen stall is the primary
  protection**. (Lowering to 500 mA was tested and reverted — it false-trips normal motion.)
- Normalized source line endings to LF; collapsed spurious double-spacing in
  `can_service.c`, `sensor_mt6701.c`, and `motor_controller.h`; fixed tab indentation
  in `board_driver.c`.

### Removed
- Dead `SystemMonitor*` API and `SystemMonitor_t` from `system_state` (superseded by
  `control_protection.c`); removed the no-op `SystemStateTickMs()`.
- Unused `CanServiceSendStatusFrame`, `CanServiceSendFault`, `CanStatusFrame_t`, and the
  `CAN_STATUS_FAULT_*` / `CAN_STD_ID_{BROADCAST,COMMAND_BASE,FAULT_BASE}` macros.
- Unused `CalibStorageClear`; removed redundant `BoardSetMotorEnable` and made
  `BoardSetMotorDuty` static.

## [0.1.0] - 2026-05-29

### Added
- Initial APM32F103CB port of the ESP32 slave firmware: motor controller (PD position
  loop + trapezoidal profile), MT6701 software-I²C driver, CAN service, end-stop
  calibration with flash persistence, and debug UART. Imported as the project's
  first commit.
