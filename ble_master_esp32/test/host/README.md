# Host Unit Tests

Native (host-CPU) unit tests for the pure-logic app modules. They compile the
real `buttons.c` and `lightshow.c` against mock HALs (`mock_hal.c`), so no
ESP-IDF toolchain or hardware is required.

## Run

```bash
cd ble_master_esp32/test/host
make            # builds and runs both test binaries
```

Expected tail:

```
15 checks, 0 failed       # test_buttons
19 checks, 0 failed       # test_lightshow
=== all host tests passed ===
```

## Coverage

- **`test_buttons`** — software debounce window, single press event per falling
  edge, no retrigger while held, release/re-press, short-bounce rejection, and
  independence of the two buttons.
- **`test_lightshow`** — both strips start OFF, the `OFF→SOLID→BLINK→BREATHE→
  RAINBOW→OFF` cycle, per-strip independence, out-of-range index safety, OFF
  clears the strip, static patterns refresh only once, and animated patterns
  refresh every tick.

These run fast and deterministically, making them suitable for CI.
