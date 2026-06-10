"""
L2-M12 — IPROPI current-sampling accuracy.

`AdcServiceReadMotorCurrentMilliAmp()` converts the DRV8231 IPROPI mirror
voltage (sense resistor + gain from board_config.h) into a motor current in
mA. STATUS exposes both the raw ADC count (`ipropi_raw`) and the converted
`current_ma`. This test checks the conversion against a bench multimeter in
series with the motor supply, to within ±10 % (issue EMBD-20).

  * M12a (auto): at rest, with the motor de-energised, `current_ma` reads near
    zero — a baseline / offset sanity check.
  * M12b (manual): the operator establishes a *steady* motor current they can
    read on the multimeter (let the motor push gently against a stop, or apply
    a light finger load — keep it below ~0.8 A so the stall protection doesn't
    trip), reads the meter, and types the value in amps. The harness averages
    `current_ma` over ~1 s and asserts the deviation is within ±10 %.

Reports the MEASURED firmware current, the meter value, and the % deviation
(issue reporting rule — no bare PASS/FAIL).
"""

import time

import pytest

from apm32_shell import (
    DebugShell,
    ANGLE_OP_MAX_DEG,
    ANGLE_OP_MIN_DEG,
)

pytestmark = pytest.mark.current

REST_CURRENT_MAX_MA = 150       # de-energised baseline ceiling
TOLERANCE_FRAC = 0.10           # ±10 % per the issue
MIN_LOAD_MA = 80                # below this the comparison is just noise


def _prompt(request: pytest.FixtureRequest, msg: str) -> str:
    """Prompt the operator; return the typed line. Needs `pytest -s`."""
    capman = request.config.pluginmanager.getplugin("capturemanager")
    try:
        if capman is not None:
            with capman.global_and_fixture_disabled():
                return input(f"\n>>> {msg}\n    > ")
        return input(f"\n>>> {msg}\n    > ")
    except EOFError:
        pytest.skip("current test needs an interactive terminal "
                    "(stdin closed; run with `pytest -s`).")
        return ""


@pytest.mark.current
def test_current_at_rest_near_zero(shell: DebugShell) -> None:
    """De-energised baseline: motor stopped, current should be ~0."""
    shell.stop()
    time.sleep(0.2)
    mean, vals = shell.current_ma_avg(samples=12)
    raw = shell.status()["ipropi_raw"]

    print(
        f"\n[M12a] rest current MEASURED = {mean:.0f} mA "
        f"(samples {min(vals)}–{max(vals)} mA, ipropi_raw={raw})")

    assert mean <= REST_CURRENT_MAX_MA, (
        f"resting current {mean:.0f} mA exceeds {REST_CURRENT_MAX_MA} mA — "
        "IPROPI offset / sense-resistor scaling looks wrong, or the motor is "
        "still energised.")


@pytest.mark.current
@pytest.mark.manual
def test_current_matches_multimeter(
        shell: DebugShell, request: pytest.FixtureRequest) -> None:
    """Compare the firmware's current_ma against a series multimeter, ±10 %."""
    # Energise the motor so it draws current the meter can see. A reduced-speed
    # push toward the operating-range edge; the operator adds a light holding
    # load to hold a steady, sub-stall current.
    shell.move(ANGLE_OP_MIN_DEG + 1.0)
    shell.wait_for(lambda s: s["status"] in (0, 2, 3), timeout=4.0)

    _prompt(request,
            "Command sent next will push the motor. Be ready to apply a LIGHT "
            "finger load (or let it lean on a soft stop) to hold a STEADY "
            "current under ~0.8 A. Press <Enter>.")
    shell.can("ctrl", int((ANGLE_OP_MAX_DEG - 1.0) * 100), 4000)

    reading = _prompt(request,
                      "Hold the load steady. Read the SERIES multimeter and "
                      "type the motor current in AMPS (e.g. 0.42):")
    try:
        meter_a = float(reading.strip())
    except ValueError:
        pytest.skip(f"could not parse meter reading {reading!r} as amps")

    meter_ma = meter_a * 1000.0
    mean, vals = shell.current_ma_avg(samples=20, gap=0.05)
    shell.stop()

    if meter_ma < MIN_LOAD_MA:
        pytest.skip(
            f"meter reading {meter_a:.3f} A is below the {MIN_LOAD_MA} mA floor "
            "where a ±10 % comparison is meaningful — apply more load.")

    dev_frac = abs(mean - meter_ma) / meter_ma
    print(
        f"\n[M12b] MEASURED firmware current = {mean:.0f} mA "
        f"(samples {min(vals)}–{max(vals)} mA)\n"
        f"       multimeter (series)       = {meter_ma:.0f} mA\n"
        f"       deviation                 = {dev_frac*100:.1f} % "
        f"(limit ±{TOLERANCE_FRAC*100:.0f} %)")

    assert dev_frac <= TOLERANCE_FRAC, (
        f"firmware current {mean:.0f} mA deviates {dev_frac*100:.1f} % from the "
        f"meter's {meter_ma:.0f} mA — exceeds ±{TOLERANCE_FRAC*100:.0f} %. Check "
        "the sense resistor / IPROPI gain constants in board_config.h.")
