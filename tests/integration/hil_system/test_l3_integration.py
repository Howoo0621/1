"""EMBD-22 L3 — dual-board integration over CAN, driven through the gateway.

The ESP32-C3 gateway is the only thing we talk to (UART0): host command lines in,
one-line JSON out (gateway status + every APM32 node's CAN feedback). These tests
exercise the ESP32 <-> APM32 CAN path and assert on that JSON, printing the
MEASURED quantity per item (issue EMBD-22 reporting rule). Bus-level timing /
frames (e.g. e-stop <=100 ms, raw 0x00 broadcast) are the CAN sniffer's job —
noted where relevant; here we bound the host-observable behaviour.

Preconditions: >=1 APM32 slave on the 50 kbit/s bus (120 Ω both ends), rotors
free, nodes calibrated (motion items skip with guidance if a node never arrives).
Run on the dual-board bench:  pytest -s hil_system -m l3
"""

from __future__ import annotations

import time

import pytest

from system_helpers import (
    SystemGateway, MOTOR_START_DELAY_MS, CALIBRATION_TIMEOUT_MS,
    height_window_for_angle_tol,
)

pytestmark = pytest.mark.l3


def _prompt(request: pytest.FixtureRequest, msg: str) -> None:
    capman = request.config.pluginmanager.getplugin("capturemanager")
    try:
        ctx = capman.global_and_fixture_disabled() if capman else None
        if ctx:
            with ctx:
                input(f"\n>>> {msg}\n    press <Enter> when done ")
        else:
            input(f"\n>>> {msg}\n    press <Enter> when done ")
    except EOFError:
        pytest.skip("needs an interactive terminal (run with `pytest -s`).")


def test_l3_01_bus_enumeration(gateway: SystemGateway, nodes: list[int]) -> None:
    """L3-01: each node feeds back its own id (0x001–0x006), no ID conflict."""
    again = sorted(gateway.query_nodes(timeout=5.0))
    print(f"\n[L3-01] MEASURED enumerated nodes = {nodes}; re-query = {again}")

    assert all(1 <= i <= 6 for i in nodes), f"node id out of 1..6: {nodes}"
    assert len(nodes) == len(set(nodes)), f"duplicate node ids: {nodes}"
    assert again == nodes, (
        f"node set changed between queries {nodes} -> {again} — ID flapping / "
        "collision on the bus?")


@pytest.mark.motion
def test_l3_02_unicast_control(gateway: SystemGateway, nodes: list[int]) -> None:
    """L3-02: only the addressed node moves."""
    target = nodes[0]
    before = gateway.query_nodes(timeout=4.0)
    cur = before.get(target, {}).get("height", 0)
    goal = 40 if cur > 127 else 210

    gateway.move_one(target, goal)
    arrived = gateway.wait_node(target, {"arrived"}, timeout=14.0)
    if arrived is None:
        pytest.skip(f"node {target} never reached ARRIVED — is it calibrated/free?")

    after = gateway.query_nodes(timeout=4.0)
    others_running = [n for n in nodes
                      if n != target and after.get(n, {}).get("status") == "running"]
    print(f"\n[L3-02] commanded node {target}->{goal}; arrived height="
          f"{arrived.get('height')}; other nodes running={others_running}")
    assert not others_running, f"non-addressed nodes moved: {others_running}"


@pytest.mark.motion
def test_l3_03_broadcast_control(gateway: SystemGateway, nodes: list[int]) -> None:
    """L3-03: commanding every node makes all of them execute and arrive.

    (The gateway emits one CONTROL frame per node id; a raw target=0x00 broadcast
    CONTROL frame is the CAN-injector variant — the slave firmware accepts it,
    but the gateway does not source it. Validate that with the sniffer/injector.)
    """
    goal = 127
    heights = [-1.0] * 6
    for n in nodes:
        heights[n - 1] = goal
    gateway.move(heights)

    done = gateway.wait_status("queue_complete", timeout=len(nodes) * 12 + 10)
    final = gateway.query_nodes(timeout=4.0)
    not_arrived = [n for n in nodes if final.get(n, {}).get("status") != "arrived"]
    print(f"\n[L3-03] all nodes ->{goal}; queue_complete={bool(done)}; "
          f"final statuses={ {n: final.get(n, {}).get('status') for n in nodes} }")
    assert done is not None, "queue never completed for the broadcast move"
    assert not not_arrived, f"nodes that did not arrive: {not_arrived}"


@pytest.mark.motion
def test_l3_04_byte_order_position_roundtrip(gateway: SystemGateway,
                                             nodes: list[int]) -> None:
    """L3-04: big-endian position/PWM verified end-to-end (command height ->
    reported height tracks). Little-endian calibration events are checked in
    L3-05 (raw_count 0..16383, raw angles 0..360)."""
    target = nodes[0]
    tol = height_window_for_angle_tol(1.5)
    results = []
    for goal in (40, 210):
        gateway.move_one(target, goal)
        obj = gateway.wait_node(target, {"arrived"}, timeout=14.0)
        if obj is None:
            pytest.skip(f"node {target} did not arrive — calibrate it first.")
        got = obj.get("height")
        results.append((goal, got))
        assert abs(got - goal) <= tol, (
            f"big-endian position round-trip off: commanded {goal}, reported "
            f"{got} (tol ±{tol}) — endianness or mapping mismatch")
    print(f"\n[L3-04] big-endian round-trips (cmd->reported height): {results} "
          f"(tol ±{tol})")


@pytest.mark.motion
def test_l3_05_calibration_broadcast(gateway: SystemGateway,
                                     nodes: list[int]) -> None:
    """L3-05: CALIB -> calibration_started, each node 'calibrated', and
    'calibration_complete'. Validates little-endian calib-event decode too."""
    gateway.calibrate()
    started = gateway.wait_status("calibration_started", timeout=5.0)
    assert started is not None, "no calibration_started after CALIB"

    budget = CALIBRATION_TIMEOUT_MS / 1000.0 + 8.0
    events = gateway.collect_events(
        r"calibrated|calibration_complete|calibration_failed|calibration_timeout",
        count=len(nodes) + 1, timeout=budget)

    calibrated = {o["id"]: o for _t, o in events
                  if o.get("status") == "calibrated" and "id" in o}
    failed = [o for _t, o in events
              if o.get("status") in ("calibration_failed", "calibration_timeout")]

    print(f"\n[L3-05] calibrated nodes={sorted(calibrated)}; "
          f"spans={ {i: calibrated[i].get('raw_span') for i in calibrated} }; "
          f"failures={[o.get('status') for o in failed]}")

    missing = [n for n in nodes if n not in calibrated]
    assert not missing, f"nodes without a 'calibrated' (0xA6 ok) event: {missing}"
    for nid, obj in calibrated.items():
        for key in ("reverse_raw", "forward_raw", "raw_span"):
            val = obj.get(key)
            assert val is not None and 0.0 <= val < 360.0, (
                f"node {nid} {key}={val} out of 0..360 — little-endian calib "
                "event decode looks wrong")
        assert obj["raw_span"] > 0.0, f"node {nid} raw_span is zero"


@pytest.mark.safety
@pytest.mark.motion
def test_l3_06_estop_propagation(gateway: SystemGateway, nodes: list[int]) -> None:
    """L3-06 (safety): e-stop halts every node. Host-observable latency is
    reported; the <=100 ms bus-level figure needs the CAN sniffer."""
    heights = [-1.0] * 6
    for n in nodes:
        heights[n - 1] = 220
    gateway.move(heights)
    gateway.wait_node(nodes[0], {"running"}, timeout=6.0)

    t0 = time.monotonic()
    gateway.estop()
    trig = gateway.wait_status("estop_triggered", timeout=3.0)
    assert trig is not None, "no estop_triggered after estop"

    stopped = False
    deadline = time.monotonic() + 4.0
    while time.monotonic() < deadline:
        st = gateway.query_nodes(timeout=1.5)
        if all(st.get(n, {}).get("status") != "running" for n in nodes):
            stopped = True
            break
    elapsed_ms = (time.monotonic() - t0) * 1000.0

    print(f"\n[L3-06] MEASURED host-observable stop = {elapsed_ms:.0f} ms "
          f"(bus-level ≤100 ms via sniffer); all nodes non-running={stopped}")
    assert stopped, "some node still RUNNING after e-stop"


@pytest.mark.motion
def test_l3_07_sequential_motion(gateway: SystemGateway, nodes: list[int]) -> None:
    """L3-07: multi-motor moves run sequentially (start interval applied), all
    arrive, none skipped/timed-out (no brownout)."""
    if len(nodes) < 2:
        pytest.skip("need >=2 nodes to observe sequential start spacing")
    heights = [-1.0] * 6
    for n in nodes:
        heights[n - 1] = 127
    gateway.move(heights)

    created = gateway.wait_status("queue_created", timeout=4.0)
    assert created is not None and created.get("count") == len(nodes), (
        f"queue_created count {created} != {len(nodes)} nodes")

    starts = gateway.collect_events(r"queue_start", count=len(nodes),
                                    timeout=len(nodes) * 12 + 10)
    skips = gateway.collect_events(r"queue_skip|queue_timeout", count=1, timeout=0.1)
    spacings = [round(b[0] - a[0], 2) for a, b in zip(starts, starts[1:])]

    print(f"\n[L3-07] {len(starts)} queue_start events; inter-start spacings="
          f"{spacings} s (start_delay {MOTOR_START_DELAY_MS} ms + move time); "
          f"skips/timeouts={len(skips)}")

    assert len(starts) == len(nodes), (
        f"only {len(starts)}/{len(nodes)} motors started — a node dropped/brownout?")
    assert not skips, "a motor was skipped/timed-out (possible brownout or stall)"
    assert spacings and min(spacings) >= 0.3, (
        f"motors did not start sequentially (spacings {spacings})")


@pytest.mark.manual
@pytest.mark.safety
def test_l3_08_bus_off_recovery(gateway: SystemGateway, nodes: list[int],
                                request: pytest.FixtureRequest) -> None:
    """L3-08 (manual): induce CAN bus-off; the gateway auto-recovers without a
    power cycle and node traffic resumes."""
    _prompt(request,
            "Induce a brief CAN bus-off: short CANH/CANL for ~1 s (or pull a "
            "terminator), then restore the bus.")
    err = gateway.wait_status(r"error", timeout=20.0)
    assert err is not None and "bus-off" in str(err.get("msg", "")).lower(), (
        f"did not see the 'CAN bus-off, recovering' report (saw {err})")

    recovered = gateway.query_nodes(timeout=8.0)
    print(f"\n[L3-08] bus-off reported; nodes after recovery = {sorted(recovered)}")
    assert recovered, "no node responses after bus-off — did not auto-recover"
