# Hardware-in-the-loop testing — APM32F103 slave

The HIL harness exercises three integration paths on real hardware:

1. **CAN command dispatch** — frames are injected through a UART debug
   shell so no external CAN adapter is required. The shell calls the
   same `ProcessCanCommand()` that the on-chip bxCAN ISR feeds, so the
   protocol parser, state machine, and motor‑controller wiring are
   covered. (Bus-level timing and the transceiver itself are NOT
   covered — for that you need a real CAN adapter.)
2. **0° → ~90° closed‑loop positioning** using the MT6701 absolute
   angle as ground truth. The achievable range is the firmware's
   operating window ~[1.5°, 71.5°] (set by calibration margins in
   `app_config.h`); the suite hits the largest in-range targets that
   still respect those margins.
3. **Stall protection** — the current/angle-frozen protection in
   `ControlProtectionUpdate()` (≥800 mA + frozen for ≥500 ms).
   Interactive: you physically hold the rotor.

## 1. Build the test firmware

```bash
conda activate apm32-dev
cmake -S motor_control_apm32/GPIO_Toggle \
      -B motor_control_apm32/GPIO_Toggle/build-test \
      -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE="$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake" \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DBUILD_TEST_FIRMWARE=ON \
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build motor_control_apm32/GPIO_Toggle/build-test --parallel
cmake --build motor_control_apm32/GPIO_Toggle/build-test --target flash
```

Keep production builds in `build-gcc/` and test builds in `build-test/`
so you can't accidentally flash the test image to a shipping unit.

## 2. Run pytest

```bash
conda activate apm32-dev
pip install -r motor_control_apm32/tests/hil/requirements.txt
cd motor_control_apm32/tests/hil

# Smoke + CAN dispatch + motion (rotor free):
pytest -m "smoke or can or motion"

# Stall test (interactive — hold the rotor when prompted):
pytest -s -m manual

# Everything:
pytest -s
```

Override the serial port if autodetect picks the wrong one:

```bash
APM32_PORT=/dev/cu.wchusbserial5B7E0078091 pytest
```

## 3. What each test verifies

| File | Markers | Verifies |
|---|---|---|
| `test_smoke.py::test_ping` | smoke | UART shell is present (firmware built with `-DBUILD_TEST_FIRMWARE=ON`). |
| `test_smoke.py::test_status_fields_present` | smoke | STATUS schema matches what the harness expects. |
| `test_smoke.py::test_sensor_alive` | smoke | MT6701 error counter is below threshold (wiring + magnet sanity). |
| `test_can.py::test_query_does_not_change_state` | can | QUERY is side‑effect free. |
| `test_can.py::test_estop_clears_motion` | can | ESTOP after a CONTROL frame stops PWM. |
| `test_can.py::test_control_frame_dispatches_target` | can | CONTROL writes `target_angle` into the motor controller. |
| `test_can.py::test_out_of_range_targets_are_clipped_or_ignored` | can | Targets outside `[ANGLE_OP_MIN, ANGLE_OP_MAX]` are clamped, not faulted. |
| `test_can.py::test_config_updates_min_pwm` | can | CONFIG frame field handling. |
| `test_motor_sweep.py::test_sensor_reads_in_range_at_rest` | motion | Resting MT6701 reading is within the calibrated window. |
| `test_motor_sweep.py::test_position_target_reached` | motion | For each target in `SWEEP_POINTS`, reach `ARRIVED` within tolerance. |
| `test_motor_sweep.py::test_full_sweep_round_trip` | motion | Forward + reverse full sweep, exercises both directions. |
| `test_motor_sweep.py::test_monotonic_progress` | motion | Angle increases monotonically during a forward MOVE (no jitter‑driven reversals). |
| `test_stall.py::test_stall_protection_trips` | stall, manual | With rotor locked, fault latches as STALL or OVERCURRENT within ≤2.5 s. |
| `test_stall.py::test_fault_clears_and_motion_resumes` | stall, manual | `FAULT_CLR` re‑enables motion after a stall. |

## 4. UART debug shell reference

Commands are case-insensitive, line-terminated by `\n`. Replies are
prefixed `[TS] ` so the existing 500 ms periodic debug output on
USART1 doesn't confuse parsers.

| Command | Reply | Notes |
|---|---|---|
| `PING` | `[TS] PONG` | Liveness probe. |
| `HELP` | `[TS] commands: ...` | List supported verbs. |
| `STATUS` | `[TS] STATUS k=v ...` | One line of K=V tokens. Schema in `conftest.py`. |
| `MOVE <angle_x100> [speed]` | `[TS] OK MOVE dispatched` | Closed‑loop position command. Angle in centidegrees. |
| `STOP` | `[TS] OK STOP dispatched` | Emergency stop. |
| `CALIB` | `[TS] OK CALIB started` | Start the auto‑calibration sweep directly (`CalibrationStart()`). Rotor must be free. |
| `FAULT_CLR` | `[TS] OK FAULT cleared` | Clear latched protection. |
| `CAN_QUERY` | `[TS] OK CAN_QUERY` | Dispatches a CAN QUERY frame. |
| `CAN_ESTOP` | `[TS] OK STOP dispatched` | Dispatches a CAN ESTOP frame. |
| `CAN_CTRL <angle_x100> <value>` | `[TS] OK CAN_CTRL dispatched` | Dispatches a CAN CONTROL frame. |
| `CAN_CFG <ext_hex> <pwm> <to_s> <rep_s>` | `[TS] OK CAN_CFG dispatched` | Dispatches a CAN CONFIG frame. **`CAN_CFG A5 0 0 0`** exercises the production CAN-triggered calibration path (`ext_cmd = 0xA5`, `CAN_CONFIG_CMD_CALIBRATE`) — the same `ProcessCanCommand()` branch a real master broadcast hits, so it verifies recalibration end-to-end without a CAN adapter. |

## 5. Limitations

- **No bxCAN coverage.** The frame‑injection path bypasses the
  peripheral. Test the real bus with the master board and/or a
  USB‑CAN adapter (`python-can`) before signing off.
- **0° to 90° is shorthand.** The mechanical operating window is
  ~70° wide (1.5–71.5°). Outside that, the firmware clamps or refuses.
- **Calibration data persistence.** Tests assume the slave was
  calibrated at least once. Run `MOVE` after `CALIB` if a fresh device
  is connected.

## 6. References

- *AN102 APM32F103/STM32F103 Compatibility*, Geehy Semiconductor.
- MagnTek, *MT6701 Datasheet rev 1.5* (SSI absolute angle protocol).
- STMicroelectronics, *RM0008 Reference Manual* §24 USART, §22 bxCAN.
