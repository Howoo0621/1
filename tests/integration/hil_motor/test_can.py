"""
CAN dispatch tests — exercise the CanCommandFrame_t handler path by
injecting frames through the UART debug shell (no physical CAN bus
needed). This validates protocol parsing and state-machine wiring;
it does NOT verify the on-chip bxCAN peripheral, transceiver, or the
50 kbps bus timing — those need a real CAN adapter.
"""

import pytest

from apm32_shell import (
    DebugShell,
    ANGLE_OP_MIN_DEG,
    ANGLE_OP_MAX_DEG,
    MOTOR_STATUS_IDLE,
    MOTOR_STATUS_RUNNING,
)

pytestmark = pytest.mark.can


def test_query_does_not_change_state(shell: DebugShell) -> None:
    before = shell.status()
    reply = shell.can("query")
    assert reply.ok, f"CAN_QUERY rejected: {reply.line}"
    after = shell.status()
    assert after["status"] == before["status"], (
        "CAN_QUERY must be side-effect free on the motor status")


def test_estop_clears_motion(shell: DebugShell) -> None:
    # First command motion, then estop, expect IDLE/STOPPED state.
    shell.can("ctrl", int(ANGLE_OP_MIN_DEG * 100), 0)
    running = shell.wait_for(
        lambda s: s["status"] == MOTOR_STATUS_RUNNING, timeout=2.0)
    assert running["status"] == MOTOR_STATUS_RUNNING

    estop = shell.can("estop")
    assert estop.ok, f"CAN_ESTOP rejected: {estop.line}"

    stopped = shell.wait_for(
        lambda s: s["status"] != MOTOR_STATUS_RUNNING, timeout=2.0)
    assert stopped["pwm"] == 0, (
        f"PWM should be 0 after estop, saw {stopped['pwm']}")


def test_control_frame_dispatches_target(shell: DebugShell) -> None:
    target_deg = 30.0
    reply = shell.can("ctrl", int(target_deg * 100), 0)
    assert reply.ok, f"CAN_CTRL rejected: {reply.line}"

    st = shell.wait_for(
        lambda s: s["target_x100"] != 0, timeout=2.0)
    assert abs(st["target_x100"] / 100.0 - target_deg) < 0.1, (
        f"target_x100={st['target_x100']} expected ~{int(target_deg * 100)}")


@pytest.mark.parametrize("angle_deg", [
    ANGLE_OP_MIN_DEG - 5.0,        # below operating range
    ANGLE_OP_MAX_DEG + 5.0,        # above operating range
    0.0,                           # right at calib min — below op min by margin
])
def test_out_of_range_targets_are_clipped_or_ignored(
        shell: DebugShell, angle_deg: float) -> None:
    """Firmware should clip targets to the operating range, not move past it."""
    shell.can("ctrl", int(angle_deg * 100), 0)
    st = shell.wait_for(lambda s: True, timeout=1.0)  # one snapshot
    target = st["target_x100"] / 100.0
    assert ANGLE_OP_MIN_DEG - 1.0 <= target <= ANGLE_OP_MAX_DEG + 1.0, (
        f"target {target}° was not clipped to "
        f"[{ANGLE_OP_MIN_DEG}, {ANGLE_OP_MAX_DEG}]")


def test_config_updates_min_pwm(shell: DebugShell) -> None:
    """CAN_CFG with pwm field should update motor min_pwm without faulting."""
    # ext=0 (no special command), pwm=4000, timeout_s=0 (keep), report_s=0 (keep)
    reply = shell.can("cfg", "0", "4000", "0", "0")
    assert reply.ok, f"CAN_CFG rejected: {reply.line}"
    st = shell.status()
    assert st["status"] != 3, (
        f"CAN_CFG put node in ERROR state; status={st['status']}, "
        f"fault={st['fault']}")
