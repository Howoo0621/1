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
cmake -S motor_control_apm32/app \
      -B motor_control_apm32/app/build-test \
      -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE="$(pwd)/motor_control_apm32/cmake/arm-none-eabi.cmake" \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DBUILD_TEST_FIRMWARE=ON \
      -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build motor_control_apm32/app/build-test --parallel
cmake --build motor_control_apm32/app/build-test --target flash
```

Keep production builds in `build-gcc/` and test builds in `build-test/`
so you can't accidentally flash the test image to a shipping unit.

## 2. Run pytest

```bash
conda activate apm32-dev
pip install -r tests/requirements.txt
cd tests/integration/hil_motor

# Smoke + CAN dispatch + motion (rotor free):
pytest . -m "smoke or can or motion"

# Stall test (interactive — hold the rotor when prompted):
pytest . -s -m manual

# Everything:
pytest -s
```

### L2‑M08–M13 (this issue, EMBD‑20)

```bash
cd tests/integration/hil_motor

# M08 trapezoidal profile (rotor free; also capture a scope trace of PWM/current):
pytest . -s -m trapezoid

# M13 bounded CAN move + return (rotor free, must be calibrated):
pytest . -m "can and motion" -k validate

# M11 calibration + power-cycle persistence (rotor free; you power-cycle on prompt):
pytest . -s -m calib

# M12 current vs multimeter (you set a steady load and type the meter reading):
pytest . -s -m current

# M09 stall + M10 timeout (interactive, you manipulate the shaft):
pytest . -s -m "stall or timeout_fault"
```

Each test prints the **measured** value (peak velocity, time‑to‑fault,
calibration span/drift, current deviation, displacement) — never a bare
PASS/FAIL. Save the pytest stdout and the M08 oscilloscope screenshot as the
evidence attachments the issue asks for.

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
| `test_stall.py::test_stall_protection_trips` | stall, manual | (L2‑M09) With rotor locked, fault latches as STALL or OVERCURRENT within ≤2.5 s. |
| `test_stall.py::test_fault_clears_and_motion_resumes` | stall, manual | (L2‑M09) `FAULT_CLR` re‑enables motion after a stall. |
| `test_trapezoid.py::test_trapezoidal_profile_respects_limits` | trapezoid, motion | (L2‑M08) Reconstructs shaft velocity/accel from MT6701 telemetry; peak vel ≤120 dps, accel ≤360 dps², no overshoot past dead‑band. |
| `test_timeout.py::test_command_timeout_latches_and_clears` | timeout_fault, manual | (L2‑M10) A move kept RUNNING (operator slips the shaft) latches `MOTOR_FAULT_TIMEOUT` at ~6 s; `FAULT_CLR` recovers. |
| `test_calibration.py::test_calibration_completes_via_can_config` | calib, manual | (L2‑M11) `CAN_CFG A5…` sweep sets `calib_ok`; raw limit span is plausible. |
| `test_calibration.py::test_calibration_persists_across_power_cycle` | calib, manual | (L2‑M11) Stored map (cal_min/max/span) unchanged across a power cycle — CRC‑valid Flash record reloaded. |
| `test_current.py::test_current_at_rest_near_zero` | current | (L2‑M12) De‑energised `current_ma` baseline ≤150 mA. |
| `test_current.py::test_current_matches_multimeter` | current, manual | (L2‑M12) `current_ma` within ±10 % of a series multimeter at a steady load. |
| `test_validate_move.py::test_bounded_can_move_and_return` | can, motion | (L2‑M13) Bounded CAN_CTRL move out + back, rotor displaces and returns, no fault latched. |

## 4. UART debug shell reference

Commands are case-insensitive, line-terminated by `\n`. Replies are
prefixed `[TS] ` so the existing 500 ms periodic debug output on
USART1 doesn't confuse parsers.

| Command | Reply | Notes |
|---|---|---|
| `PING` | `[TS] PONG` | Liveness probe. |
| `HELP` | `[TS] commands: ...` | List supported verbs. |
| `STATUS` | `[TS] STATUS k=v ...` | One line of K=V tokens. Base fields in `test_smoke.py`. Adds `ipropi_raw`, `current_ma` (L2‑M12), and `cal_min_x100`/`cal_max_x100`/`cal_span_x100` (the stored MT6701 limit map, centi‑degrees, for L2‑M11 persistence). |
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
- **No CAN report‑frame observation.** L2‑M11 checks the *end state* of
  calibration (`calib_ok` + a persisted, CRC‑valid map) over UART. The
  on‑bus `0xA7` limit‑event frames and the `0xA6` ok=1 result frame are
  not visible to this shell — verify those with the master board / a CAN
  sniffer (`tests/integration/hil_master`).
- **L2‑M10 is not push‑button.** With a free rotor a move just arrives;
  with a locked rotor the stall detector wins. Isolating the 6 s timeout
  needs the operator to keep the shaft gently moving (never still, never
  arriving), so the test is `manual`.

## 6. References

- *AN102 APM32F103/STM32F103 Compatibility*, Geehy Semiconductor.
- MagnTek, *MT6701 Datasheet rev 1.5* (SSI absolute angle protocol).
- STMicroelectronics, *RM0008 Reference Manual* §24 USART, §22 bxCAN.
