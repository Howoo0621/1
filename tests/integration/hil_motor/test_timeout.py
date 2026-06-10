"""
L2-M10 — command-execution timeout fault.

`motor_ctrl_update()` accumulates `timeout_counter` every control tick a
position move stays in RUNNING. If it exceeds `timeout_ms`
(`DEFAULT_TIMEOUT_MS` = 6000 ms) before the motor reaches ARRIVED — and
before the angle-frozen stall detector trips (~2 s) — it latches
`MOTOR_FAULT_TIMEOUT`.

Why this is a MANUAL test
-------------------------
With a free rotor the motor simply arrives in ~1–2 s, so the timeout never
fires. With the rotor hard-locked the *stall* detector wins at ~2 s, not the
timeout. To isolate the 6 s timeout path the rotor must stay in motion yet
never settle — i.e. the operator slips / slowly back-drives the shaft so the
angle keeps changing (defeating stall) while the controller can't reach the
target (defeating arrival). That is a hand action at the bench, hence
`manual`. The lower-speed command below widens that window.

Records the MEASURED time-to-fault in ms (issue EMBD-20 reporting rule) and
confirms FAULT_CLR recovers the node.
"""

import time

import pytest

from apm32_shell import (
    DebugShell,
    ANGLE_OP_MIN_DEG,
    ANGLE_OP_MAX_DEG,
    DEFAULT_TIMEOUT_MS,
    MOTOR_FAULT_TIMEOUT,
    MOTOR_FAULT_STALL,
)

pytestmark = [pytest.mark.timeout_fault, pytest.mark.manual]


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
        pytest.skip("timeout test needs an interactive terminal "
                    "(stdin closed; run with `pytest -s`).")


def test_command_timeout_latches_and_clears(
        shell: DebugShell, request: pytest.FixtureRequest) -> None:
    # Park near one end so a move to the far end has the full range to traverse.
    shell.move(ANGLE_OP_MIN_DEG + 1.0)
    shell.wait_for(lambda s: s["status"] in (0, 2, 3), timeout=4.0)

    _prompt(request,
            "Keep the shaft SLOWLY MOVING by hand for the next ~7 s — do NOT "
            "hold it dead still (that trips STALL) and do NOT let it reach the "
            "far end. The goal is 'always moving, never arriving'.")

    # Reduced speed limit (value=4000 PWM) so the motor can't outrun your hand.
    reply = shell.can("ctrl", int((ANGLE_OP_MAX_DEG - 1.0) * 100), 4000)
    assert reply.ok, f"CAN_CTRL rejected: {reply.line}"

    t0 = time.monotonic()
    final = shell.wait_for(
        lambda s: s["fault"] != 0 or s["status"] == 3,
        timeout=(DEFAULT_TIMEOUT_MS / 1000.0) + 4.0,
    )
    elapsed_ms = (time.monotonic() - t0) * 1000.0

    print(
        f"\n[M10] MEASURED time-to-fault = {elapsed_ms:.0f} ms "
        f"(timeout_ms = {DEFAULT_TIMEOUT_MS})\n"
        f"      fault={final['fault']} status={final['status']} "
        f"angle={final['angle_x100']/100:.2f}° target={final['target_x100']/100:.2f}°")

    if final["fault"] == MOTOR_FAULT_STALL:
        pytest.skip(
            f"STALL fired at {elapsed_ms:.0f} ms instead of TIMEOUT — the "
            "shaft was held too still. Keep it gently moving and re-run.")

    assert final["fault"] == MOTOR_FAULT_TIMEOUT, (
        f"expected MOTOR_FAULT_TIMEOUT ({MOTOR_FAULT_TIMEOUT}), got "
        f"fault={final['fault']} status={final['status']}")

    # Should fire close to the configured window, not far early/late.
    assert elapsed_ms >= DEFAULT_TIMEOUT_MS * 0.7, (
        f"timeout fired suspiciously early ({elapsed_ms:.0f} ms < "
        f"{DEFAULT_TIMEOUT_MS * 0.7:.0f} ms) — did the move never start?")
    assert elapsed_ms <= DEFAULT_TIMEOUT_MS + 2500, (
        f"timeout fired late ({elapsed_ms:.0f} ms > "
        f"{DEFAULT_TIMEOUT_MS + 2500} ms)")

    # Recovery: FAULT_CLR must drop the latched motor fault, then a fresh
    # command must be accepted again. (The STATUS `timeout` field is the
    # *ControlProtection* command-watchdog flag — a separate mechanism that
    # FAULT_CLR does not touch; it self-clears on the next command's
    # timestamp, so we don't assert on it here.)
    _prompt(request, "RELEASE the shaft — let it move freely again.")
    shell.fault_clear()
    assert shell.status()["fault"] == 0, "FAULT_CLR did not clear timeout fault"

    resumed = shell.move(ANGLE_OP_MIN_DEG + 2.0)
    assert resumed.ok, f"node did not accept a move after recovery: {resumed.line}"
    s = shell.wait_for(lambda st: st["status"] in (1, 2), timeout=3.0)
    assert s["fault"] == 0, f"fault re-latched on the recovery move: {s}"
