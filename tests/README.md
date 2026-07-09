# Tests

All tests and test tools for both boards live here, grouped by platform:

```
tests/
├── requirements.txt     # python deps for everything below (pip install -r)
├── host/                # C unit tests — run on the host CPU, no hardware
│   ├── ble/             #   ESP32 gateway logic: buttons, lightshow, ota_bridge, enum_logic
│   └── motor/           #   APM32 logic: OTA protocol state machine, sensor-error logic
├── integration/         # pytest HIL suites (bench hardware required)
│   ├── pytest.ini       #   shared config (bare `pytest` collects the two single-board suites)
│   ├── hil_motor/       #   APM32 slave HIL — UART debug shell (-DBUILD_TEST_FIRMWARE=ON)
│   ├── hil_master/      #   ESP32-C3 gateway HIL — UART0 console + BLE (bleak)
│   └── hil_system/      #   dual-board L3+L4: host→BLE/UART→gateway→CAN→nodes (run explicitly)
├── python/              # python tools & pytest HIL suites
│   ├── pytest.ini       #   shared config for the suites below
│   ├── ble_test.py      #   interactive BLE client (bleak), scans for "VeryFun"
│   ├── hil_motor/       #   APM32 slave HIL — EMBD-20 board tests (L2, M08–M13) + captured test_data/
│   └── hil_master/      #   ESP32-C3 gateway HIL — UART0 console
├── web/                 # browser test apps
│   ├── web_ble_test.html  # direct Web Bluetooth dashboard (Chrome/Edge; Bluefy on iOS)
│   ├── index.html         # websocket dashboard, pairs with web_gateway.py
│   └── web_gateway.py     # serial(115200)↔websocket(8765) bridge, has simulation mode
└── ios/                 # native SwiftUI BLE control app — complete Xcode project
    ├── DCMotorBLE.xcodeproj  # open & run (see ios/README.md for signing)
    ├── project.yml           # XcodeGen spec the project is generated from
    └── iOS_BLE_App.swift
```

All tools speak the current gateway protocol: BLE service `0xFFE0`
(TX notify `0xFFE1`, RX write `0xFFE2`), device name `VeryFun BLE`,
heights `0–254` over 6 motors, JSON actions (`query`/`estop`/`calibrate`)
plus CSV motion and `CFG` lines. See [`docs/esp32c3-apm32f103_firmware_specs.md`](../docs/esp32c3-apm32f103_firmware_specs.md)
(host command set §19, reporting §20, bring-up checklist §26) for the full spec.

## Host C unit tests (no hardware, CI-safe)

```bash
make -C tests/host/ble      # ESP32 gateway modules (4 binaries)
make -C tests/host/motor    # APM32 modules (test_ota, test_sensor_error)
```

Note: `host/ble/test_ota_bridge` loops the master OTA bridge against the real
slave protocol; `host/motor/test_ota` tests the slave state machine in
isolation. They are complementary, not duplicates.

## HIL pytest suites (bench hardware required)

```bash
conda activate apm32-dev          # or any env with the deps
pip install -r tests/requirements.txt
cd tests/integration

pytest hil_motor -m "smoke or can or motion"   # APM32 slave (APM32_PORT=... to pin the port)
pytest hil_motor -s -m manual                  # interactive stall test
pytest hil_master                              # ESP32 master (MASTER_PORT=... to pin the port)
pytest                                         # the two single-board suites

# Dual-board system suite (L3 integration + L4 acceptance) — run explicitly, as
# it shares the gateway UART0 with hil_master:
pytest -s hil_system -m l3                      # integration over CAN
pytest -s hil_system -m l4                      # acceptance (BLE + UART)
```

The EMBD-20 board-level suites (L2 HIL, M08–M13) live in `tests/python` and
supersede `integration/hil_motor` and `integration/hil_master`; the old copies
stay until `hil_system` (which imports from `integration/hil_master`) migrates.
Run them the same way from `tests/python`:

```bash
cd tests/python
pytest hil_motor                               # APM32 slave, M08–M13 board tests
pytest hil_master                              # ESP32 master console checks
```

The suites skip cleanly when no board is connected. Suite-specific setup is in
`integration/hil_master/README.md` and `integration/hil_system/README.md`; the
HIL build/run guide is in the root `README.md` (Test section).

## Manual / interactive tools

- **`web/web_ble_test.html`** — open directly in Chrome/Edge (Web Bluetooth
  needs HTTPS, localhost, or a local file). On iPhone use Bluefy/WebBLE.
- **`web/index.html` + `web/web_gateway.py`** — when BLE is unavailable:
  `python tests/web/web_gateway.py` bridges the gateway's UART to
  `ws://localhost:8765`, then open `index.html`. Runs in simulation mode if
  no serial port is found.
- **`python/ble_test.py`** — `python tests/python/ble_test.py`, interactive BLE
  client for manual checks.
- **`ios/`** — complete Xcode project (`DCMotorBLE.xcodeproj`): open, set your
  signing team, ⌘R onto an iPhone. Deploy guide in `ios/README.md`.
