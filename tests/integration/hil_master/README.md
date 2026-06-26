# ESP32-C3 Master HIL Tests

Hardware-in-the-loop tests for the `ble_esp32` (ESP32-C3-MINI-1) BLE/CAN
gateway. Two transports:

- **UART0 console** (log + JSON status, 115200 8N1) — observed; one read-only
  query injected. Tests B01–B03, B06.
- **Bluetooth LE** (via `bleak` on the host radio) — discovery, GATT, MTU,
  re-advertise. Tests B04, B05, B07.

This covers the L2-B01–B07 items of EMBD-21 (B08 was done earlier).

## Prerequisites

- The master firmware built and flashed (see `ble_esp32/README.md`).
- The board's **UART0** (IO21 TX / IO20 RX, GND) on a USB-UART bridge (WCH
  CH340), **or** the board's native USB if the console is routed there.
- For the BLE tests: a working host Bluetooth adapter + `bleak`
  (`pip install -r ../../requirements.txt`). On macOS, BLE scanning is often
  blocked by the privacy sandbox — those tests then **skip**; validate from a
  Linux/BlueZ host or the iOS/Web client.

## Run

```bash
cd tests/integration/hil_master
pip install -r ../../requirements.txt

# UART checks (auto-detects a USB-serial port, skipping the APM32 'wchusbserial'):
MASTER_PORT=/dev/cu.usbserial-XXXX pytest -v -m hil -k "master or robustness"

# BLE checks (need a host BLE radio):
pytest -v -s -m ble

# B01 boot banner + B06 NVS-wipe robustness are interactive — use -s:
pytest -s -m manual
```

Each test prints the **measured** value (banner latency, heartbeat period,
discovery latency, negotiated MTU, re-advertise interval) — no bare PASS/FAIL.
Save the pytest stdout and a BLE-client session log as the issue's evidence.

## What is covered

| Item | Test | Checks |
|------|------|--------|
| B01 | `test_master.py::test_boot_banner_no_reboot_loop` | Banner after reset, then no panic / repeated banner (reboot loop). Measures banner latency. Skips auto-reset if DTR/RTS not wired to EN (falls back to a passive stability watch). |
| B02 | `test_master.py::test_heartbeat_alive_and_period` | Periodic `{"status":"gateway_alive","id":0}`; measures the period (~1 s). |
| B03 | `test_master.py::test_query_returns_json_status_report` | `{"action":"query"}` → `{"status":"queried"}`, no angle/height (gateway has no sensor). |
| B03 | `test_master.py::test_can_bus_error_counters` | Parses the `[CAN] state=.. TEC=.. REC=..` diagnostics line; asserts no `BUS_OFF`, and TEC/REC = 0 on a populated bus (skips the zero-error check master-only when `rx=0`). |
| B04 | `test_ble.py::test_advertising_discoverable` | Name `VeryFun BLE` + service `0xFFE0` discoverable in < 5 s; measures discovery latency. |
| B05 | `test_ble.py::test_gatt_characteristics_and_mtu` | TX `0xFFE1` (notify) / RX `0xFFE2` (write); negotiated MTU ≥ 247 (target 512). |
| B06 | `test_init_robustness.py::test_survives_cleared_nvs` | After an NVS wipe, UART + CAN + heartbeat + query still work, no panic (manual). |
| B07 | `test_ble.py::test_readvertise_and_reconnect` | After a disconnect, re-advertises within ~5 s and reconnects. |

If no UART port / BLE advertiser is found the relevant tests **skip** rather
than fail, so the suite is safe to run without hardware.
