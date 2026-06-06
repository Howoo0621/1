# ESP32 Gateway — Host Unit Tests

Native (host-CPU) unit tests for the pure-logic app modules of the ESP32-C3
master/gateway (`ble_esp32/main/app/`). They compile the real modules against
mock HALs (`mock_hal.c`), so no ESP-IDF toolchain or hardware is required.

## Run

```bash
cd tests/host/ble
make            # builds and runs all four test binaries
```

Ends with `=== all host tests passed ===` on success.

## Coverage

- **`test_buttons`** — software debounce window, single press event per falling
  edge, no retrigger while held, release/re-press, short-bounce rejection, and
  independence of the two buttons.
- **`test_lightshow`** — both strips start OFF, the `OFF→SOLID→BLINK→BREATHE→
  RAINBOW→OFF` cycle, per-strip independence, out-of-range index safety, OFF
  clears the strip, static patterns refresh only once, and animated patterns
  refresh every tick.
- **`test_ota_bridge`** — the master OTA bridge (`ota.c`, XMODEM-1K → CAN)
  looped against the real slave protocol state machine
  (`motor_control_apm32/common/ota_protocol.c`); catches cross-implementation
  desyncs. Complements `tests/host/motor/test_ota`, which tests the slave
  state machine in isolation.
- **`test_enum_logic`** — master-driven node-id assignment (POLL/OFFER/ACK/
  ASSIGN): thundering herd, collisions, freed slots, dropped roll calls.

These run fast and deterministically, making them suitable for CI.
