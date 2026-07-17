# ESP32-C3 BLE/CAN Gateway

ESP-IDF firmware for the **ESP32-C3-MINI-1** board acting as the BLE/CAN
gateway of the motor network. The board has **no local motor and no MT6701
sensor**: it receives commands from a host (UART or BLE), forwards them to the
APM32 motor slaves over CAN, aggregates their feedback, and reports status back
to the host. It also drives local status LEDs and two WS2812 strips, and bridges
firmware-over-CAN OTA updates to the slaves.

The code is organised into three layers — **config / HAL / app** — so the
business logic stays independent of the ESP32 SDK and can be ported to another
MCU by reimplementing only the HAL.

## 1. Board (ESP32-C3-MINI-1)

Production board is the **Bluetooth controller v1.1**
(`../hardware/esp32-c3-mini/v1.1/`), which added the onboard status LED and
the two micro-switch buttons. GPIO11–17 are bonded to the module's internal
SPI flash — never use them for I/O.

| Peripheral        | GPIO | Notes                                            |
|-------------------|------|--------------------------------------------------|
| Push button BUT1  | IO3  | Starts/stops the **ball-return** mode FSM        |
| Push button BUT2  | IO10 | Starts/stops the **random-terrain** mode FSM     |
| BOOT button       | IO9  | Long-press (~1.5 s) starts bus-wide calibration  |
| WS2812 strip 0    | IO4  | 9 px (button 1), shows the RETURN mode state (RMT) |
| WS2812 strip 1    | IO5  | 11 px (button 2), shows the RANDOM mode state (RMT) |
| Onboard status LED| IO0  | Single WS2816C, driven over SPI                  |
| CAN (TWAI) TX/RX  | IO7 / IO6 | SIT65HVD230 transceiver                     |
| UART0 (host)      | —    | 115200 baud, see `config/board_config.h`         |

Exact pins, the CAN bit rate (50 kbit/s) and queue depths live in
`config/board_config.h`.

## 2. Directory Structure

```text
main/
├── main.c                 # Boot, init, main loop + UART/diagnostics tasks
├── app/                   # Application layer (chip-independent logic)
│   ├── gateway.c/.h        # Command parsing, motor task queue, CAN dispatch/RX
│   ├── mode_fsm.c/.h       # Per-button mode FSM (IDLE/RUNNING/FINISHED/ERROR)
│   ├── motor_cmd.c/.h      # Ball-return step sequencer + random-terrain presets
│   ├── enum_logic.c/.h     # Node-id enumeration protocol logic (host-testable)
│   ├── enum_manager.c/.h   # Master-driven daisy-chain node-id assignment
│   ├── ble_message.c/.h    # Send JSON telemetry to UART + BLE together
│   ├── buttons.c/.h        # Debounce, short/long-press events for 3 buttons
│   ├── indicator.c/.h      # Onboard status-LED colour, blink + auto-off timer
│   ├── lightshow.c/.h      # Two independent WS2812 strip animation machines
│   ├── height_map.c/.h     # Sine-curve angle <-> 0..254 height conversion
│   ├── config_mgr.c/.h     # Runtime config, persisted to NVS
│   ├── ota.c/.h            # Firmware-over-CAN bridge (host XMODEM -> CAN)
│   └── ble_ota.c/.h        # BLE OTA of the gateway itself (dual partition + rollback)
├── hal/                   # Hardware abstraction layer (chip-specific)
│   ├── hal_ble*            # NimBLE GATT serial pass-through (Nordic UART UUIDs)
│   ├── hal_can*            # TWAI send/receive + bus-off recovery
│   ├── hal_uart*           # UART0 text RX / binary TX
│   ├── hal_led*            # Onboard WS2816C status LED (SPI)
│   ├── hal_strip*          # Two external WS2812 strips (RMT)
│   ├── hal_button*         # Active-low GPIO read
│   ├── hal_storage*        # NVS key/value store
│   └── hal_system*         # Delay + uptime
└── config/
    ├── app_config.h        # Tunables: limits, timeouts, calibration params
    └── board_config.h      # Pinout, CAN/UART config
```

## 3. Layers

- **`config/`** — `board_config.h` for the chip/PCB/pinout; `app_config.h` for
  application tunables (height-difference limit, timeouts, report period,
  calibration thresholds). Change `board_config.h` first when re-pinning.
- **`hal/`** — drives hardware only, no business decisions. Each module is a
  thin `hal_*` interface (`.h`) plus an ESP32 implementation (`hal_*_esp32.c`).
  Porting to another MCU means reimplementing the `.c` files against the same
  `.h` interfaces.
- **`app/`** — the gateway logic. `main.c` only wires the modules together and
  runs the loop.

## 4. main.c — boot and loop

Init order: boot diagnostics → `config_mgr_init` → `hal_can/uart/led_init` →
`buttons_init` / `lightshow_init` → `gateway_init` → `ble_ota_init` →
`hal_ble_init` (aborts on failure so a bad OTA image rolls back) →
`mode_fsm_init` / `motor_cmd_init` → `gateway_broadcast_config` →
`ble_ota_rollback_check` (marks a freshly-OTA'd image valid). Two tasks are
spawned: `uart_rx` (parses host lines) and `diag` (prints SYS/BLE/CAN/enum
status once a second). Both loop and diagnostics pause completely while a
CAN-OTA or BLE-OTA transfer is active.

The main loop runs every `CONTROL_LOOP_MS` (10 ms):

1. `gateway_can_health_check` — recover the bus if it went bus-off.
2. `gateway_can_rx_handler` — drain CAN RX (motor status + calibration events).
3. `gateway_update_motor_queue` — advance / start the next queued motor.
4. `indicator_tick` — count down the status-LED timer.
5. `buttons_poll` — button 1 → `mode_fsm_on_button(RETURN)`, button 2 →
   `mode_fsm_on_button(RANDOM)`, BOOT long-press → `gateway_start_calibration()`
   (the onboard LED blinks amber while a calibration is in progress).
6. `mode_fsm_tick` / `motor_cmd_tick` — advance the mode FSMs and the motor
   step sequencer, then map each mode's FSM state to its strip's lightshow
   effect (`lightshow_set_effect`).
7. `lightshow_tick` — advance strip animations.
8. Every `report_s` seconds: emit a `gateway_alive` JSON report.

Both BLE and UART receive paths feed the same `gateway_process_line()` parser,
so every command works over either channel, and every JSON reply
(`ble_message_send*`) goes to both.

## 5. Host Command Protocol

| Command       | Format                                                        |
|---------------|---------------------------------------------------------------|
| Motion        | `<timestamp>,<h1>,<h2>,<h3>,<h4>,<h5>,<h6>[,<limit>]`          |
| Single motor (debug) | `ONESHOT,<node>,<height>` — one direct CAN frame, no queue/retry |
| Emergency stop| `{"action":"estop"}`                                          |
| Status query  | `{"action":"query"}`                                          |
| Firmware version | `VERSION` — replies with the gateway app version           |
| Calibration   | `CALIB` (aliases `{"action":"calibrate"}` / `"calibration"`)  |
| Config        | `CFG,<max_diff>,<async_delay>,<min_pwm>,<timeout_s>,<report_s>[,<motor_start_delay>]` |
| Slave OTA (app) | `OTA,<node>,<size>,<crc32hex>` then an XMODEM-1K binary stream |
| Slave OTA (bootloader) | `OTABL,<node>,<size>,<crc32hex>` — writes the slave's boot region (brick risk, see root README) |
| Gateway BLE OTA | `OTA_START:<size>:<crc32hex>` on text char `0xFFE2`, then binary chunks on `0xFFE3` (stop-and-wait ACK) — see `app/ble_ota.h` |

- **Motion**: heights are `0..254` (`-1` skips a motor); `timestamp` rejects
  stale/out-of-order commands; adjacent-motor height difference is checked
  against `limit` (or the configured `max_diff`). Targets are queued and the
  motors are started sequentially with `motor_start_delay` between them.
- **Emergency stop**: clears the queue and broadcasts the CAN ESTOP frame.
- **Calibration**: broadcasts the CAN CONFIG calibrate command to all slaves and
  forwards their `calibration_*` progress as JSON. Each slave runs its MT6701
  end-stop sweep and persists the angle map — see `../docs/esp32c3-apm32f103_firmware_specs.md` §18.
- **Config**: saved to NVS and immediately re-broadcast to the slaves. Shorter
  forms are accepted; omitted trailing fields keep their stored values.
- **OTA**: reboots the target slave into its CAN bootloader, then forwards the
  host's XMODEM image as CAN data frames. See
  `../docs/esp32c3-apm32f103_firmware_specs.md` §11 (architecture) and the root `README.md` (operator runbook).

Status replies are JSON, e.g. `{"motor":"DC", "id":1, "status":"running", "height":120}`.
The full message schema is documented in `../docs/esp32c3-apm32f103_firmware_specs.md` §18.

## 6. Local UI

- **Onboard LED** (`indicator`): red on error, blue on accepted command, green
  on CAN activity, amber blink while a calibration is running. Driven over SPI
  so the two RMT channels stay free for strips.
- **WS2812 strips** (`lightshow`): each strip mirrors its button's mode-FSM
  state via the effect layer — IDLE = white solid, RUNNING = yellow-green
  breathing, FINISHED = three fast yellow-green blinks, ERROR = continuous
  orange-red blink. (The legacy button-cycled OFF → SOLID → BLINK → BREATHE →
  RAINBOW patterns still exist behind `lightshow_next_pattern()` but are no
  longer wired to the buttons.)
- **Buttons** (`buttons` + `mode_fsm`): button 1 toggles the ball-return mode,
  button 2 the random-terrain mode — mutually exclusive, starting one stops the
  other; a press on a mode in ERROR clears it and retries. A ~1.5 s long-press
  of BOOT starts a bus-wide motor calibration.

## 7. Build

Requires ESP-IDF 6.0.x (see the repo `README.md` / `environment.yml`).

```bash
idf.py set-target esp32c3   # first time only
idf.py build
idf.py flash monitor
```

Uses the custom `partitions.csv` (dual 1.9 MB OTA slots `ota_0`/`ota_1` +
`otadata` + coredump) with app rollback enabled — required by the BLE OTA.

> The on-board CH340 exposes only TX/RX/GND (no auto-reset): enter download
> mode manually before flashing — hold **BOOT (IO9)**, tap **RST**, release
> BOOT — and flash at 115200 (the macOS WCH driver wedges after a 460800
> flash). See the root `README.md` for details.

## 8. Tests

Host-side unit tests (no hardware) for the pure-logic modules live in
`tests/host/ble/` (repo root) — run `make` there to build and run
`test_buttons`, `test_lightshow`, `test_ota_bridge` and `test_enum_logic`.
The interactive BLE/web/iOS test tools live in `tests/python/`, `tests/web/`
and `tests/ios/`; the master HIL pytest suite is `tests/integration/hil_master/`.
See `tests/README.md`.

## 9. Porting to another MCU

1. Keep the `app/` modules and the `hal/*.h` interfaces unchanged.
2. Adjust `config/board_config.h` for the new pinout/buses.
3. Reimplement each `hal_*_<platform>.c` against the existing `.h`.
