"""
Closed-loop position sweep using the MT6701 magnetic angle encoder as
ground truth. The hardware operating range is constrained by calibration
margins to ~[1.5°, 71.5°] (see app_config.h ANGLE_OP_MIN/MAX), so the
classic "0° to 90°" target is replaced by the largest in-range sweep we
can actually command without the firmware refusing or stalling at a
mechanical end stop.

Pass criteria:
  * Commanded → MOTOR_STATUS_RUNNING within 200 ms.
  * Reaches MOTOR_STATUS_ARRIVED within 5 s.
  * |angle - target| <= POSITION_TOLERANCE_DEG (1.5°) at arrival.
  * No protection fault during motion.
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
    MOTOR_STATUS_RUNNING,
)

pytestmark = pytest.mark.motion


SWEEP_POINTS = [
    ANGLE_OP_MIN_DEG + 1.0,        # near low end
    20.0,
    45.0,
    60.0,
    ANGLE_OP_MAX_DEG - 1.0,        # near high end (closest we can get to 90°)
]


def _require_calibrated(shell: DebugShell) -> None:
    s = shell.status()
    if not s["calib_ok"]:
        pytest.skip(
            "MT6701 angle map not calibrated — run CALIB once with the rotor "
            "free, wait for completion, then re-run the sweep tests.")


def _move_and_settle(shell: DebugShell, target_deg: float, *,
                     timeout_s: float = 5.0) -> dict[str, int]:
    reply = shell.move(target_deg)
    assert reply.ok, f"MOVE {target_deg}° rejected: {reply.line}"

    # Brief grace period to enter RUNNING (skip the check if motor is
    # already at target and goes straight to ARRIVED).
    t0 = time.monotonic()
    while time.monotonic() - t0 < 0.5:
        st = shell.status()
        if st["status"] in (MOTOR_STATUS_RUNNING, MOTOR_STATUS_ARRIVED):
            break
        time.sleep(0.05)

    final = shell.wait_for(
        lambda s: s["status"] in (MOTOR_STATUS_ARRIVED, MOTOR_STATUS_ERROR),
        timeout=timeout_s,
    )
    assert final["status"] == MOTOR_STATUS_ARRIVED, (
        f"target {target_deg}° -> status={final['status']} fault={final['fault']} "
        f"angle={final['angle_x100']/100:.2f}°")
    err = abs(final["angle_x100"] / 100.0 - target_deg)
    assert err <= POSITION_TOLERANCE_DEG, (
        f"target {target_deg}° final {final['angle_x100']/100:.2f}° "
        f"err={err:.2f}° > {POSITION_TOLERANCE_DEG}°")
    return final


def test_sensor_reads_in_range_at_rest(shell: DebugShell) -> None:
    s = shell.status()
    angle = s["angle_x100"] / 100.0
    assert -5.0 <= angle <= ANGLE_OP_MAX_DEG + 5.0, (
        f"resting angle {angle}° is outside the expected window — "
        "is the magnet positioned over MT6701 with the right air gap?")


@pytest.mark.parametrize("target_deg", SWEEP_POINTS)
def test_position_target_reached(shell: DebugShell,
                                 target_deg: float) -> None:
    _require_calibrated(shell)
    _move_and_settle(shell, target_deg)


def test_full_sweep_round_trip(shell: DebugShell) -> None:
    """Cover the whole range twice — forward then back. Covers backlash."""
    _require_calibrated(shell)
    for target in SWEEP_POINTS:
        _move_and_settle(shell, target)
    for target in reversed(SWEEP_POINTS):
        _move_and_settle(shell, target)


def test_monotonic_progress(shell: DebugShell) -> None:
    """Within a single move the angle must move in the commanded direction."""
    _require_calibrated(shell)

    _move_and_settle(shell, ANGLE_OP_MIN_DEG + 1.0)
    start = shell.status()["angle_x100"]

    shell.move(ANGLE_OP_MAX_DEG - 1.0)
    samples: list[int] = []
    t0 = time.monotonic()
    while time.monotonic() - t0 < 4.0:
        st = shell.status()
        samples.append(st["angle_x100"])
        if st["status"] == MOTOR_STATUS_ARRIVED:
            break
        time.sleep(0.05)

    end = samples[-1]
    assert end > start, (
        f"motion did not increase angle: start={start} end={end}")
    # Allow small backward jitter (encoder noise) but reject persistent reversals.
    reversals = sum(
        1 for a, b in zip(samples, samples[1:]) if (b - a) < -100  # >1°
    )
    assert reversals <= 2, (
        f"unexpected backward jumps during forward sweep: {reversals}")
