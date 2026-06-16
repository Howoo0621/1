# Dual-board System HIL Tests (EMBD-22, L3 + L4)

End-to-end integration + acceptance for the **whole chain**: host → BLE/UART →
ESP32-C3 gateway → CAN (50 kbit/s) → one or more APM32 slave nodes. Everything is
driven through the gateway and observed via its one-line JSON (gateway status +
each node's CAN feedback), so no CAN adapter is needed to *drive* — a parallel
CAN sniffer is only for the evidence captures the issue asks for.

Builds on the sibling suites: it reuses `hil_master/master_console.py` (UART
console) and `hil_master/ble_client.py` (bleak) via the import path.

> **Run this suite on its own** — it shares the gateway's single UART0 with
> `hil_master`, so don't collect both in one invocation. It is intentionally
> *not* in `pytest.ini`'s `testpaths`; invoke it explicitly.

## Bench

- Both boards on the same 50 kbit/s bus, **120 Ω at both ends**.
- ESP32-C3 gateway UART0 on a USB-UART bridge (or `MASTER_PORT=...`).
- ≥1 APM32 slave, rotors **free** and **calibrated** (motion items skip if a
  node never reaches ARRIVED).
- L4 BLE items need a host BLE radio + `bleak` (skip on macOS-blocked scanning —
  use Linux/BlueZ or the iOS/Web client).
- A parallel **CAN sniffer** for the required captures (enumeration, calibration,
  e-stop, bus-off).

## Run

```bash
cd tests/integration
pytest -s hil_system -m l3            # L3 integration over CAN
pytest -s hil_system -m l4            # L4 acceptance (BLE + UART)
pytest -s hil_system                  # everything (L3 + L4)
pytest -s hil_system -m "manual"      # interactive: L3-08 bus-off, L4-07 fault
SOAK_MINUTES=5 pytest -s hil_system -k soak   # shorten the L4-08 endurance soak
```

Each test prints the **measured** value (stop latency, mapping error, start
spacing, MTU, re-advertise time, soak counters) — no bare PASS/FAIL. Attach the
pytest stdout + the CAN-sniffer captures + a BLE-client session log as evidence.

## Coverage

| Item | Test | Checks (measured) | Notes |
|------|------|-------------------|-------|
| L3-01 | `test_l3_01_bus_enumeration` | each node feeds back id 1..6, stable, no collision | static |
| L3-02 | `test_l3_02_unicast_control` | only the addressed node moves | motion |
| L3-03 | `test_l3_03_broadcast_control` | all nodes execute + arrive | gateway sends per-node CONTROL; raw 0x00-broadcast = sniffer/injector |
| L3-04 | `test_l3_04_byte_order_position_roundtrip` | big-endian position round-trips (cmd→reported height) | little-endian validated in L3-05 |
| L3-05 | `test_l3_05_calibration_broadcast` | `0xA5`→ per-node `calibrated`/`calibration_complete`; raw fields sane (little-endian) | motion, free rotors |
| L3-06 | `test_l3_06_estop_propagation` | e-stop halts all nodes; host-observable latency | **safety**; ≤100 ms is bus-level (sniffer) |
| L3-07 | `test_l3_07_sequential_motion` | sequential start spacing; all arrive, no skip/timeout | motion; needs ≥2 nodes |
| L3-08 | `test_l3_08_bus_off_recovery` | bus-off → auto-recover, traffic resumes | **manual**, **safety** |
| L4-01 | `test_l4_01_connect_and_query` | BLE query returns full status for all nodes | **ble** |
| L4-02 | `test_l4_02_height_mapping_and_skip` | 0–254→0–75° within ±1.5°; `-1` skips | motion |
| L4-04 | `test_l4_04_estop_over_ble` | BLE e-stop halts + is recoverable | **ble, safety** |
| L4-05 | `test_l4_05_dual_channel_parity` | identical JSON on BLE notify + UART | **ble** |
| L4-06 | `test_l4_06_disconnect_resilience` | motors safe after BLE drop; re-advertise + reconnect restores control | **ble**, motion |
| L4-07 | `test_l4_07_single_node_fault_isolation` | one stalled node reported by id; others unaffected | **manual**, motion |
| L4-08 | `test_l4_08_soak` | 30-min soak: no disconnect/frame-loss/fault | **slow, manual** (`SOAK_MINUTES`) |

Release gates: any **critical** failure blocks release; **L3-06 / L4-04**
(safety) failing is auto-BLOCKED.
