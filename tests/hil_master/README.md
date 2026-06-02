# ESP32-C3 Master HIL Tests

Hardware-in-the-loop tests for the `ble_master_esp32` (ESP32-C3-MINI-1) BLE/CAN
gateway. They observe the master's UART0 console (log + JSON status, 115200 8N1)
and inject a read-only query command.

## Prerequisites

- The master firmware built and flashed (see `ble_master_esp32/README.md`).
- The board's **UART0** (IO21 TX / IO20 RX, GND) connected to a USB-UART bridge,
  **or** the board's native USB if the console is routed there.

## Run

```bash
cd tests/hil_master
pip install -r requirements.txt
# Auto-detects a USB-serial port (skips the APM32 'wchusbserial' bridge).
# If detection is ambiguous, set the port explicitly:
MASTER_PORT=/dev/cu.usbserial-XXXX pytest -v
```

## What is covered

| Test                 | Checks                                                        |
|----------------------|--------------------------------------------------------------|
| `test_gateway_alive` | Periodic `{"status":"gateway_alive","id":0}` JSON on UART0    |
| `test_query_response`| `{"action":"query"}` → `{"status":"queried"}`, no angle/height (gateway has no sensor) |
| `test_boot_banner`   | Startup banner after reset (skips if the bridge can't auto-reset) |

If no port is found the suite **skips** rather than fails, so it is safe to run
in CI without hardware.
