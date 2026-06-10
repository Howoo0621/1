"""
L2-M13 — bounded CAN micro-move and return, no fault latch.

The release gate: a small, in-range position move via the CAN_CTRL path
(`ProcessCanCommand` CONTROL branch) out and back, confirming the rotor
actually displaces, returns near the start, and latches NO protection fault.
This is the pytest form of validate_can_move.py so it shows up in the report;
the standalone script remains for a quick manual one-shot.
"""

import time

import pytest

from apm32_shell import (
    DebugShell,
    ANGLE_OP_MIN_DEG,
    ANGLE_OP_MAX_DEG,
    POSITION_TOLERANCE_DEG,
    MOTOR_STATUS_ARRIVED,
    MOTOR_STATUS_ERROR,
)

pytestmark = [pytest.mark.can, pytest.mark.motion]

SMALL_DELTA_DEG = 8.0
SETTLE_TIMEOUT_S = 5.0
MIN_DISPLACEMENT_DEG = 1.0


def _require_calibrated(shell: DebugShell) -> None:
    if not shell.status()["calib_ok"]:
        pytest.skip("MT6701 not calibrated — run test_calibration first.")


def _can_move(shell: DebugShell, target_deg: float) -> dict[str, int]:
    reply = shell.can("ctrl", int(round(target_deg * 100)), 0)
    assert reply.ok, f"CAN_CTRL {target_deg:.2f}° rejected: {reply.line}"
    t0 = time.monotonic()
    last = shell.status()
    while time.monotonic() - t0 < SETTLE_TIMEOUT_S:
        last = shell.status()
        if last["status"] in (MOTOR_STATUS_ARRIVED, MOTOR_STATUS_ERROR):
            break
        time.sleep(0.1)
    return last


def test_bounded_can_move_and_return(shell: DebugShell) -> None:
    _require_calibrated(shell)

    start = shell.status()["angle_x100"] / 100.0
    target = start + SMALL_DELTA_DEG
    if target > ANGLE_OP_MAX_DEG - 1.0:
        target = start - SMALL_DELTA_DEG
    target = max(ANGLE_OP_MIN_DEG + 0.5, min(ANGLE_OP_MAX_DEG - 0.5, target))

    out = _can_move(shell, target)
    far = out["angle_x100"] / 100.0
    back = _can_move(shell, start)
    home = back["angle_x100"] / 100.0

    displacement = abs(far - start)
    return_err = abs(home - start)
    faulted = out["fault"] or back["fault"]

    print(
        f"\n[M13] bounded CAN move {start:.2f}->{target:.2f}->{start:.2f}°\n"
        f"      MEASURED displacement at far point = {displacement:.2f}° "
        f"(commanded {abs(target-start):.2f}°)\n"
        f"      MEASURED return error              = {return_err:.2f}°\n"
        f"      far status={out['status']} fault={out['fault']}  "
        f"return status={back['status']} fault={back['fault']}")

    assert not faulted, (
        f"protection fault latched during a bounded micro-move: "
        f"out.fault={out['fault']} back.fault={back['fault']}")
    assert out["status"] == MOTOR_STATUS_ARRIVED, (
        f"far move did not reach ARRIVED: status={out['status']}")
    assert back["status"] == MOTOR_STATUS_ARRIVED, (
        f"return move did not reach ARRIVED: status={back['status']}")
    assert displacement >= MIN_DISPLACEMENT_DEG, (
        f"rotor barely moved ({displacement:.2f}° < {MIN_DISPLACEMENT_DEG}°) — "
        "did the CAN_CTRL path actually drive the motor?")
    assert return_err <= POSITION_TOLERANCE_DEG, (
        f"did not return to start: error {return_err:.2f}° > "
        f"{POSITION_TOLERANCE_DEG}°")
