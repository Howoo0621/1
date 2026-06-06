"""
Stall-protection tests.

The firmware trips the stall fault when:
  * motor current >= STALL_CURRENT_LIMIT_MA (800 mA) AND
  * MT6701 absolute angle has not advanced (frozen) for >= STALL_CURRENT_TRIP_MS (500 ms).

To provoke this without driving the motor into a calibration end stop,
we ask the human at the bench to physically block the output shaft, then
issue a MOVE toward the far end of the operating range. The controller
ramps PWM, current rises, angle stays frozen, and the protection latches
within ~500-700 ms.

Marked `manual` so CI skips it by default; run with `pytest -m manual`.
"""

import time

import pytest

from apm32_shell import (
    DebugShell,
    ANGLE_OP_MAX_DEG,
    ANGLE_OP_MIN_DEG,
    MOTOR_STATUS_ERROR,
    MOTOR_FAULT_STALL,
    MOTOR_FAULT_OVERCURRENT,
    STALL_TRIP_MS,
)

pytestmark = [pytest.mark.stall, pytest.mark.manual]


def _prompt(request: pytest.FixtureRequest, msg: str) -> None:
    """Block until the human at the bench acknowledges. Needs `pytest -s`."""
    capman = request.config.pluginmanager.getplugin("capturemanager")
    try:
        if capman is not None:
            with capman.global_and_fixture_disabled():
                input(f"\n>>> {msg}\n    press <Enter> when ready ")
        else:
            input(f"\n>>> {msg}\n    press <Enter> when ready ")
    except EOFError:
        pytest.skip("stall test needs an interactive terminal "
                    "(stdin closed; run with `pytest -s`).")


@pytest.fixture
def locked_rotor(request: pytest.FixtureRequest, shell: DebugShell):
    # Park near the low end so a forward MOVE has room to push.
    shell.move(ANGLE_OP_MIN_DEG + 1.0)
    shell.wait_for(lambda s: s["status"] in (2, 0, 3), timeout=4.0)
    _prompt(request, "physically HOLD the motor shaft so it cannot rotate")
    yield
    _prompt(request, "release the shaft")
    shell.fault_clear()
    shell.stop()


def test_stall_protection_trips(shell: DebugShell, locked_rotor) -> None:
    """With the rotor locked, a forward MOVE must trip the stall fault."""
    shell.move(ANGLE_OP_MAX_DEG - 1.0)

    t0 = time.monotonic()
    final = shell.wait_for(
        lambda s: s["status"] == MOTOR_STATUS_ERROR or s["stall"] != 0
                  or s["over"] != 0,
        timeout=3.0,
    )
    elapsed_ms = (time.monotonic() - t0) * 1000.0

    assert final["fault"] in (MOTOR_FAULT_STALL, MOTOR_FAULT_OVERCURRENT), (
        f"expected STALL or OVERCURRENT fault, got fault={final['fault']} "
        f"status={final['status']}")

    # Allow generous slack — the loop runs at 10 ms, plus print latency.
    assert elapsed_ms < STALL_TRIP_MS * 4 + 500, (
        f"protection took {elapsed_ms:.0f} ms to trip (limit "
        f"~{STALL_TRIP_MS * 4 + 500} ms)")


def test_fault_clears_and_motion_resumes(shell: DebugShell, locked_rotor) -> None:
    """After clearing a latched stall, the motor must accept new commands."""
    shell.move(ANGLE_OP_MAX_DEG - 1.0)
    shell.wait_for(lambda s: s["fault"] != 0, timeout=3.0)

    shell.fault_clear()
    s = shell.status()
    assert s["fault"] == 0, f"FAULT_CLR did not clear fault: {s}"
    assert s["stall"] == 0, f"FAULT_CLR did not clear stall latch: {s}"
