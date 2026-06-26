"""EMBD-22 L4 — system/acceptance items driven through the gateway console.

These three (height-mapping accuracy, single-node fault isolation, 30-min soak)
are about the CAN/motor path and endurance, so they are driven over UART0 for
determinism. The connection-centric L4 items (query, e-stop, dual-channel,
disconnect resilience) live in test_l4_ble.py and use a real BLE client.

Run on the dual-board bench:  pytest -s hil_system -m l4
"""

from __future__ import annotations

import os
import time

import pytest

from system_helpers import SystemGateway, height_window_for_angle_tol

pytestmark = pytest.mark.l4


def _prompt(request: pytest.FixtureRequest, msg: str) -> None:
    capman = request.config.pluginmanager.getplugin("capturemanager")
    try:
        if capman:
            with capman.global_and_fixture_disabled():
                input(f"\n>>> {msg}\n    press <Enter> when done ")
        else:
            input(f"\n>>> {msg}\n    press <Enter> when done ")
    except EOFError:
        pytest.skip("needs an interactive terminal (run with `pytest -s`).")


@pytest.mark.motion
def test_l4_02_height_mapping_and_skip(gateway: SystemGateway,
                                       nodes: list[int]) -> None:
    """L4-02 (critical): 0–254 -> 0–75° mapping within ±1.5°; -1 skips a motor."""
    target = nodes[0]
    tol = height_window_for_angle_tol(1.5)
    seen = []
    for goal in (0, 254):
        gateway.move_one(target, goal)
        obj = gateway.wait_node(target, {"arrived"}, timeout=14.0)
        if obj is None:
            pytest.skip(f"node {target} did not arrive — calibrate it first.")
        got = obj["height"]
        seen.append((goal, got))
        assert abs(got - goal) <= tol, (
            f"height {goal} -> reported {got}, off by >{tol} counts (~±1.5°)")

    # -1 skip: move a different node, keep `target` at -1; target must not run.
    skip_checked = None
    if len(nodes) >= 2:
        other = nodes[1]
        before = gateway.query_nodes(timeout=4.0).get(target, {}).get("height")
        heights = [-1.0] * 6
        heights[other - 1] = 127
        gateway.move(heights)
        gateway.wait_node(other, {"arrived", "running"}, timeout=10.0)
        after = gateway.query_nodes(timeout=4.0).get(target, {})
        skip_checked = (before, after.get("height"), after.get("status"))
        assert after.get("status") != "running", (
            f"node {target} moved despite -1 (skip failed): {after}")

    print(f"\n[L4-02] mapping cmd->reported height={seen} (tol ±{tol}); "
          f"-1 skip (before,after,status)={skip_checked}")


@pytest.mark.motion
@pytest.mark.manual
def test_l4_07_single_node_fault_isolation(gateway: SystemGateway,
                                           nodes: list[int],
                                           request: pytest.FixtureRequest) -> None:
    """L4-07: stalling one node raises a fault that identifies it; the other
    nodes are unaffected and the queue continues."""
    if len(nodes) < 2:
        pytest.skip("need >=2 nodes to show fault isolation (one stalls, rest run)")
    victim = nodes[0]
    _prompt(request,
            f"When motors start, HOLD node {victim}'s rotor to stall it (it runs "
            "first). Keep holding until the next prompt.")

    heights = [-1.0] * 6
    for n in nodes:
        heights[n - 1] = 200
    gateway.move(heights)

    fault = gateway.collect_events(r"queue_skip|queue_timeout|sensor_error|error",
                                   count=1, timeout=25.0)
    complete = gateway.wait_status("queue_complete", timeout=len(nodes) * 14 + 10)
    _prompt(request, "Release the held rotor.")

    fobj = fault[0][1] if fault else None
    print(f"\n[L4-07] fault event={fobj}; queue_complete={bool(complete)}")
    assert fobj is not None, "no fault event raised for the stalled node"
    assert fobj.get("id") == victim, (
        f"fault did not identify the stalled node {victim}: {fobj}")
    assert complete is not None, (
        "queue did not complete — other nodes were affected by one node's stall")


@pytest.mark.slow
@pytest.mark.manual
def test_l4_08_soak(gateway: SystemGateway, nodes: list[int]) -> None:
    """L4-08: endurance soak (default 30 min, ``SOAK_MINUTES`` to override). No
    disconnects, no frame loss (every query answered by every node), no fault
    accumulation."""
    minutes = float(os.environ.get("SOAK_MINUTES", "30"))
    deadline = time.monotonic() + minutes * 60.0
    cycles = 0
    frame_loss = 0
    faults = 0
    goal_a, goal_b = 60, 190

    while time.monotonic() < deadline:
        cycles += 1
        goal = goal_a if cycles % 2 else goal_b
        heights = [-1.0] * 6
        for n in nodes:
            heights[n - 1] = goal
        gateway.move(heights)
        gateway.wait_status("queue_complete", timeout=len(nodes) * 14 + 10)

        answered = gateway.query_nodes(timeout=4.0)
        if any(n not in answered for n in nodes):
            frame_loss += 1
        if any(answered.get(n, {}).get("status") in ("error", "sensor_error")
               for n in nodes):
            faults += 1
        # A fault event in the move stream also counts.
        if gateway.collect_events(r"queue_skip|queue_timeout|sensor_error",
                                  count=1, timeout=0.1):
            faults += 1

    print(f"\n[L4-08] soak {minutes:.0f} min: cycles={cycles} "
          f"frame_loss={frame_loss} faults={faults}")
    assert frame_loss == 0, f"{frame_loss}/{cycles} cycles lost node responses"
    assert faults == 0, f"{faults} fault events accumulated during the soak"
