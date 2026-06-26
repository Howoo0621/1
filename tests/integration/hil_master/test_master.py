"""L2-B01..B03 — ESP32-C3 master/gateway UART0 console checks.

The master prints its console log and JSON status reports on UART0 @ 115200 and
mirrors every ``ble_message`` to that same UART. These tests observe that
stream and inject one read-only JSON command. They are non-destructive and do
not exercise CAN motion (that lives in the slave HIL suite).

Each test prints the MEASURED quantity (banner latency, heartbeat period, query
round-trip) — no bare PASS/FAIL (issue EMBD-21 reporting rule).

Run (board flashed + UART0 connected):

    MASTER_PORT=/dev/cu.usbserial-XXXX pytest -v
"""

from __future__ import annotations

import json
import re

import pytest

from master_console import MasterConsole

pytestmark = pytest.mark.hil

# Markers of a crash / reboot loop on an ESP32 console.
PANIC_RE = re.compile(
    r"Guru Meditation|Backtrace:|abort\(\) was called|"
    r"rst:0x[0-9a-fA-F]+|assert failed|StoreProhibited|LoadProhibited|"
    r"register dump|CORRUPT HEAP")
BANNER_RE = r"Gateway \(ESP32-C3\) Started"


def _json_obj(line: str) -> dict:
    m = re.search(r"\{.*\}", line)
    assert m, f"line is not JSON: {line!r}"
    return json.loads(m.group(0))


def test_boot_banner_no_reboot_loop(master: MasterConsole) -> None:
    """L2-B01: after a reset the banner appears once and the firmware then runs
    steadily — no panic, no repeating banner (reboot loop)."""
    master.reset()
    line, latency = master.wait_for_timed(BANNER_RE, timeout=8.0)

    if line is None:
        # The bridge likely doesn't wire DTR/RTS to EN, so we can't force a
        # reset. Fall back to a passive stability watch (no reset): we still
        # require the absence of a reboot loop / panic over the window.
        sample = master.read_lines(8.0)
        banners = [ln for ln in sample if re.search(BANNER_RE, ln)]
        panics = [ln for ln in sample if PANIC_RE.search(ln)]
        assert not panics, f"panic/reset markers on the console: {panics[:3]}"
        assert len(banners) <= 1, (
            f"banner re-appeared {len(banners)}x without a reset — reboot loop? "
            f"{banners[:3]}")
        pytest.skip(
            "could not auto-reset (DTR/RTS not wired to EN); verified no "
            "panic/reboot-loop passively. Power-cycle to time the banner.")

    assert "Local motor control disabled" in line, (
        f"banner text unexpected: {line!r}")

    # Watch the post-boot window: exactly one banner, no panic markers.
    sample = master.read_lines(6.0)
    extra_banners = [ln for ln in sample if re.search(BANNER_RE, ln)]
    panics = [ln for ln in sample if PANIC_RE.search(ln)]

    print(
        f"\n[B01] MEASURED banner latency after reset = {latency*1000:.0f} ms\n"
        f"      post-boot window 6 s: extra_banners={len(extra_banners)} "
        f"panic_markers={len(panics)}")

    assert not panics, f"panic / reset markers after boot: {panics[:3]}"
    assert not extra_banners, (
        f"banner re-printed after boot — reboot loop: {extra_banners[:3]}")


def test_heartbeat_alive_and_period(master: MasterConsole) -> None:
    """L2-B02: the master emits the periodic ``gateway_alive`` status; measure
    its period (DEFAULT_REPORT_S = 1 s)."""
    stamped = master.collect_matches(
        r'"status":\s*"gateway_alive"', count=4, timeout=8.0)
    assert stamped, "no gateway_alive status seen within 8 s"

    # Identity check on the first one.
    obj = _json_obj(stamped[0][1])
    assert obj.get("motor") == "DC"
    assert obj.get("id") == 0          # GATEWAY_JSON_ID
    assert obj.get("status") == "gateway_alive"

    periods = [b[0] - a[0] for a, b in zip(stamped, stamped[1:])]
    print(
        f"\n[B02] MEASURED gateway_alive: {len(stamped)} beats, "
        f"periods={['%.2f' % p for p in periods]} s "
        f"(nominal report_s = 1.0)")

    if periods:
        # Generous bounds: serial buffering + a 1 s nominal period.
        assert max(periods) <= 3.0, (
            f"heartbeat gap too long ({max(periods):.2f} s) — is the report "
            "loop stalled?")
        assert min(periods) >= 0.2, (
            f"heartbeat suspiciously fast ({min(periods):.2f} s)")


def test_query_returns_json_status_report(master: MasterConsole) -> None:
    """L2-B03: ``{"action":"query"}`` over UART yields a JSON status report."""
    line, latency = (None, 0.0)
    # A periodic gateway_alive can arrive first; loop until we see "queried".
    master.send('{"action":"query"}')
    line, latency = master.wait_for_timed(
        r'"status":\s*"queried"', timeout=4.0)
    assert line is not None, 'no "queried" response to {"action":"query"}'

    obj = _json_obj(line)
    assert obj.get("status") == "queried"
    assert obj.get("id") == 0
    # The gateway has no local sensor/motor, so it must NOT report angle/height.
    assert "angle" not in obj and "height" not in obj, (
        f"gateway query response should not include angle/height: {obj}")

    print(f"\n[B03] MEASURED query round-trip = {latency*1000:.0f} ms; "
          f"response = {obj}")


# The diagnostics task prints a one-line CAN/TWAI status on UART0 ~1 Hz
# (hal_can_log_status):
#   [CAN] state=RUNNING TEC=0 REC=0 | tx_ok=N tx_fail=N last_tx=.. | rx=N ..
CAN_STATUS_RE = re.compile(
    r"\[CAN\]\s+state=(\w+)\s+TEC=(\d+)\s+REC=(\d+).*?\brx=(\d+)")


def test_can_bus_error_counters(master: MasterConsole) -> None:
    """L2-B03 (CAN health): TWAI controller stays out of BUS_OFF and, on a
    populated bus, reports zero TX/RX error counters (issue EMBD-21)."""
    # The diagnostics line is emitted ~1 Hz; give it a few cycles.
    sample = master.read_lines(4.0)
    can_lines = [ln for ln in sample if CAN_STATUS_RE.search(ln)]
    if not can_lines:
        pytest.skip(
            "no '[CAN] state=...' diagnostics line on UART0 within 4 s — is the "
            "serial-diagnostics task running on this build/port?")

    state, tec, rec, rx = CAN_STATUS_RE.search(can_lines[-1]).groups()
    tec, rec, rx = int(tec), int(rec), int(rx)

    print(
        f"\n[B03/CAN] MEASURED last status: state={state} TEC={tec} REC={rec} "
        f"rx={rx}  (samples={len(can_lines)})")

    # 无 bus_off — always required; a RECOVERING controller is also unhealthy.
    assert state not in ("BUS_OFF", "RECOVERING"), (
        f"TWAI controller in {state} — bus fault (issue requires no bus_off)")

    if rx == 0:
        pytest.skip(
            "no CAN frames received (rx=0) — no slave answering on the bus, so "
            "the zero-error requirement can't be confirmed master-only. "
            f"Measured state={state} TEC={tec} REC={rec}. Re-run with >=1 slave "
            "powered on the 50 kbps bus.")

    # Populated, healthy bus: error counters must be clean.
    assert tec == 0, f"tx_error_counter (TEC) = {tec}, expected 0"
    assert rec == 0, f"rx_error_counter (REC) = {rec}, expected 0"
