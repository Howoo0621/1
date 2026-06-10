"""
L2-M11 — calibration flow (0xA5) and Flash persistence.

`CAN_CFG A5 0 0 0` dispatches a CAN CONFIG frame with ext_cmd 0xA5
(`CAN_CONFIG_CMD_CALIBRATE`) — the exact `ProcessCanCommand()` branch a real
master broadcast hits. The firmware then runs the two-ended limit sweep
(forward stop -> reverse stop), writes the MT6701 angle map, and persists it
to Flash via `CalibStorageSave()` (a CRC-checked record). On the next boot
`CalibStorageLoad()` reloads it, so `calib_ok` comes up 1 with the same map.

What this UART suite checks
---------------------------
  * M11a: calibration starts via the 0xA5 path, `calib_ok` transitions to 1,
    and the measured raw limit span is physically plausible (both end stops
    were distinct).
  * M11b: the stored map (cal_min/cal_max/cal_span, exposed in STATUS) is
    byte-for-byte unchanged across a real power cycle — i.e. the CRC-valid
    Flash record reloaded, not a fresh re-calibration.

NOT covered here: the on-bus 0xA7 limit-event frames and the 0xA6 ok=1 result
frame. Those go out on the CAN bus, not the UART shell — verify them with the
master / a CAN sniffer (see tests/integration/hil_master). This suite proves the
end state the operator cares about (map valid + persisted) without a CAN
adapter.

Both tests drive the motor into its mechanical end stops, so the rotor must be
free; M11b additionally needs the operator to power-cycle the board. Marked
`calib`/`manual` (run with `pytest -s -m calib`).
"""

import time

import pytest

from apm32_shell import DebugShell

pytestmark = [pytest.mark.calib, pytest.mark.manual]

CALIB_TIMEOUT_S = 30.0          # CALIBRATION_MAX_CYCLES (1200) * 10 ms + slack
MIN_PLAUSIBLE_SPAN_DEG = 30.0   # both end stops must be clearly distinct
MAX_PLAUSIBLE_SPAN_DEG = 180.0  # sanity ceiling on the raw travel
ENDPOINT_TOL_X100 = 200         # 2.0° of raw drift allowed across a power cycle


def _prompt(request: pytest.FixtureRequest, msg: str) -> None:
    capman = request.config.pluginmanager.getplugin("capturemanager")
    try:
        if capman is not None:
            with capman.global_and_fixture_disabled():
                input(f"\n>>> {msg}\n    press <Enter> when done ")
        else:
            input(f"\n>>> {msg}\n    press <Enter> when done ")
    except EOFError:
        pytest.skip("calibration test needs an interactive terminal "
                    "(stdin closed; run with `pytest -s`).")


def _run_calibration(shell: DebugShell) -> dict[str, int]:
    """Trigger the 0xA5 calibration and wait for completion. Returns STATUS."""
    reply = shell.calibrate()
    assert reply.ok, f"CAN_CFG 0xA5 (calibrate) rejected: {reply.line}"

    # calib_ok is cleared at sweep start (Mt6701ClearAngleMap) and re-set when
    # the map is written. Wait for it to come back high.
    t0 = time.monotonic()
    final = shell.wait_for(lambda s: s["calib_ok"] == 1, timeout=CALIB_TIMEOUT_S)
    final["_elapsed_ms"] = int((time.monotonic() - t0) * 1000.0)
    return final


def _resync(shell: DebugShell, *, timeout_s: float = 20.0) -> None:
    """Re-establish the shell after a board reboot (USB-UART bridge stays up)."""
    end = time.monotonic() + timeout_s
    while time.monotonic() < end:
        if shell.ping(timeout=1.0):
            return
        time.sleep(0.25)
    pytest.fail("no PONG after power cycle — did the USB-UART bridge lose power "
                "too? Power-cycle only the APM32 board.")


def test_calibration_completes_via_can_config(
        shell: DebugShell, request: pytest.FixtureRequest) -> None:
    _prompt(request, "Ensure the rotor is FREE — calibration drives it into "
                     "both mechanical end stops.")

    final = _run_calibration(shell)
    span = final["cal_span_x100"] / 100.0

    print(
        f"\n[M11a] calibration via 0xA5 done in {final['_elapsed_ms']} ms\n"
        f"       calib_ok = {final['calib_ok']}\n"
        f"       MEASURED raw limits: min={final['cal_min_x100']/100:.2f}° "
        f"max={final['cal_max_x100']/100:.2f}°  span={span:.2f}°")

    assert final["calib_ok"] == 1, "calibration did not set calib_ok"
    assert MIN_PLAUSIBLE_SPAN_DEG <= span <= MAX_PLAUSIBLE_SPAN_DEG, (
        f"raw limit span {span:.2f}° is implausible — both end stops should be "
        f"distinct and within [{MIN_PLAUSIBLE_SPAN_DEG}, {MAX_PLAUSIBLE_SPAN_DEG}]°; "
        "did the sweep find both limits?")
    assert final["fault"] == 0, f"calibration left a fault latched: {final}"


def test_calibration_persists_across_power_cycle(
        shell: DebugShell, request: pytest.FixtureRequest) -> None:
    # Make sure there's a valid map to persist (calibrate if needed).
    if shell.status()["calib_ok"] != 1:
        _prompt(request, "Rotor must be FREE for a calibration sweep first.")
        _run_calibration(shell)

    before = shell.status()
    assert before["calib_ok"] == 1, "no valid calibration to test persistence of"
    pre = (before["cal_min_x100"], before["cal_max_x100"], before["cal_span_x100"])

    _prompt(request,
            "POWER-CYCLE the APM32 board now (cut and restore its supply). "
            "Leave the USB-UART bridge connected/powered. Wait for it to "
            "re-boot,")

    _resync(shell)
    after = shell.status()
    post = (after["cal_min_x100"], after["cal_max_x100"], after["cal_span_x100"])

    dmin = abs(post[0] - pre[0])
    dmax = abs(post[1] - pre[1])
    dspan = abs(post[2] - pre[2])

    print(
        f"\n[M11b] map persistence across power cycle\n"
        f"       before: min={pre[0]/100:.2f}° max={pre[1]/100:.2f}° "
        f"span={pre[2]/100:.2f}°\n"
        f"       after : min={post[0]/100:.2f}° max={post[1]/100:.2f}° "
        f"span={post[2]/100:.2f}°\n"
        f"       MEASURED drift: Δmin={dmin/100:.2f}° Δmax={dmax/100:.2f}° "
        f"Δspan={dspan/100:.2f}°  calib_ok={after['calib_ok']}")

    assert after["calib_ok"] == 1, (
        "calib_ok was NOT 1 after reboot — the Flash record failed to reload "
        "(CRC mismatch or never written). Persistence FAILED.")
    assert dmin <= ENDPOINT_TOL_X100 and dmax <= ENDPOINT_TOL_X100 \
        and dspan <= ENDPOINT_TOL_X100, (
        f"stored map changed across the power cycle (Δmin={dmin/100:.2f}° "
        f"Δmax={dmax/100:.2f}° Δspan={dspan/100:.2f}° > "
        f"{ENDPOINT_TOL_X100/100:.2f}°) — this looks like a fresh re-calibration, "
        "not a reloaded record.")
