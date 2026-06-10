"""
L2-M08 — trapezoidal speed-profile verification.

The motion planner (`motor_ctrl_update_profile` in motor_controller.c) ramps a
position setpoint with a bounded velocity (`TRAJ_MAX_VEL_DPS` = 120 dps) and a
bounded acceleration (`TRAJ_MAX_ACCEL_DPS2` = 360 dps²), then decelerates into
the target. This test commands the largest in-range sweep and reconstructs the
shaft's velocity / acceleration from MT6701 angle telemetry to confirm:

  * peak |velocity| stays at/under the profile limit (with measurement margin),
  * peak |acceleration| stays at/under the profile limit (loose margin — finite
    differencing over a ~tens-of-ms UART sampling cadence is noisy),
  * no overshoot past the target beyond the arrival dead-band.

Pass/fail prints the MEASURED peak velocity, peak acceleration and overshoot —
never a bare PASS/FAIL (issue EMBD-20 reporting rule). The oscilloscope capture
called for by the issue is the authoritative acceleration record; this harness
gives the coarse electrical-free cross-check.

Sampling is over the UART debug shell, so the effective rate is whatever a
STATUS round-trip allows (~20–50 ms). That resolves a 120 dps cruise (≈3–6° per
sample) comfortably for the velocity bound; acceleration is reported but bounded
loosely.
"""

import time

import pytest

from apm32_shell import (
    DebugShell,
    ANGLE_OP_MIN_DEG,
    ANGLE_OP_MAX_DEG,
    POSITION_ARRIVE_DEADBAND_DEG,
    TRAJ_MAX_VEL_DPS,
    TRAJ_MAX_ACCEL_DPS2,
    MOTOR_STATUS_ARRIVED,
    MOTOR_STATUS_ERROR,
)

pytestmark = [pytest.mark.trapezoid, pytest.mark.motion]

# Measurement tolerances over the (slow, jittery) UART sampling path.
VEL_TOLERANCE = 1.25        # accept up to 125 % of the profile velocity limit
ACCEL_TOLERANCE = 2.5       # accel from double-differencing is very noisy
SAMPLE_GAP_S = 0.0          # poll as fast as STATUS round-trips allow
VEL_WINDOW_S = 0.08         # smoothing window for velocity finite differences
# Encoder noise + one slow sample near arrival can read slightly past target;
# allow a small slack beyond the firmware dead-band before calling it overshoot.
POSITION_TOLERANCE_OVERSHOOT = 1.2


def _require_calibrated(shell: DebugShell) -> None:
    if not shell.status()["calib_ok"]:
        pytest.skip(
            "MT6701 angle map not calibrated — run CALIB (or test_calibration) "
            "first; the profile sweep needs a valid angle map.")


def _capture_sweep(shell: DebugShell, start_deg: float, target_deg: float,
                   *, timeout_s: float = 5.0) -> list[tuple[float, float]]:
    """Move start->target, returning [(t_seconds, angle_deg), ...]."""
    shell.move(start_deg)
    shell.wait_for(lambda s: s["status"] in (MOTOR_STATUS_ARRIVED,
                                             MOTOR_STATUS_ERROR), timeout=5.0)
    time.sleep(0.2)

    reply = shell.move(target_deg)
    assert reply.ok, f"MOVE {target_deg}° rejected: {reply.line}"

    samples: list[tuple[float, float]] = []
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout_s:
        st = shell.status()
        samples.append((time.monotonic() - t0, st["angle_x100"] / 100.0))
        if st["status"] in (MOTOR_STATUS_ARRIVED, MOTOR_STATUS_ERROR):
            break
        if SAMPLE_GAP_S:
            time.sleep(SAMPLE_GAP_S)
    return samples


def _velocity_series(samples: list[tuple[float, float]]
                     ) -> list[tuple[float, float]]:
    """Smoothed velocity (dps) via differences spanning >= VEL_WINDOW_S."""
    vels: list[tuple[float, float]] = []
    j = 0
    for i in range(len(samples)):
        # advance a window start so dt >= VEL_WINDOW_S (reduces quantization)
        while (samples[i][0] - samples[j][0]) < VEL_WINDOW_S and j < i:
            break
        k = i
        while k > 0 and (samples[i][0] - samples[k][0]) < VEL_WINDOW_S:
            k -= 1
        if k == i:
            continue
        dt = samples[i][0] - samples[k][0]
        if dt <= 0:
            continue
        v = (samples[i][1] - samples[k][1]) / dt
        vels.append((samples[i][0], v))
    return vels


def test_trapezoidal_profile_respects_limits(shell: DebugShell) -> None:
    _require_calibrated(shell)

    start = ANGLE_OP_MIN_DEG + 1.0
    target = ANGLE_OP_MAX_DEG - 1.0
    samples = _capture_sweep(shell, start, target)

    assert len(samples) >= 5, (
        f"too few angle samples ({len(samples)}) to reconstruct the profile — "
        "STATUS round-trips may be too slow; check the link.")

    final = shell.status()
    assert final["fault"] == 0, (
        f"protection fault during profiled move: fault={final['fault']}")

    vels = _velocity_series(samples)
    assert vels, "could not derive a velocity series from the angle samples"

    peak_vel = max(abs(v) for _, v in vels)

    # Acceleration: difference the velocity series over the same window.
    accels: list[float] = []
    for (t0, v0), (t1, v1) in zip(vels, vels[1:]):
        dt = t1 - t0
        if dt > 0:
            accels.append(abs(v1 - v0) / dt)
    peak_accel = max(accels) if accels else float("nan")

    angles = [a for _, a in samples]
    overshoot = max(0.0, max(angles) - target)

    vel_limit = TRAJ_MAX_VEL_DPS * VEL_TOLERANCE
    accel_limit = TRAJ_MAX_ACCEL_DPS2 * ACCEL_TOLERANCE

    print(
        f"\n[M08] sweep {start:.1f}->{target:.1f}°  n={len(samples)} samples\n"
        f"      MEASURED peak velocity   = {peak_vel:6.1f} dps   "
        f"(limit {TRAJ_MAX_VEL_DPS:.0f}, accept <= {vel_limit:.0f})\n"
        f"      MEASURED peak accel      = {peak_accel:6.1f} dps²  "
        f"(limit {TRAJ_MAX_ACCEL_DPS2:.0f}, accept <= {accel_limit:.0f})\n"
        f"      MEASURED overshoot       = {overshoot:6.2f}°    "
        f"(dead-band {POSITION_ARRIVE_DEADBAND_DEG:.2f}°)\n"
        f"      final angle = {final['angle_x100']/100:.2f}°  "
        f"status={final['status']}")

    assert peak_vel <= vel_limit, (
        f"peak velocity {peak_vel:.1f} dps exceeds profile limit "
        f"{TRAJ_MAX_VEL_DPS:.0f} dps (+{(VEL_TOLERANCE-1)*100:.0f}% margin)")
    assert peak_accel <= accel_limit, (
        f"peak acceleration {peak_accel:.1f} dps² exceeds profile limit "
        f"{TRAJ_MAX_ACCEL_DPS2:.0f} dps² — confirm against the scope capture")
    assert overshoot <= POSITION_ARRIVE_DEADBAND_DEG + POSITION_TOLERANCE_OVERSHOOT, (
        f"overshoot {overshoot:.2f}° past target exceeds dead-band "
        f"{POSITION_ARRIVE_DEADBAND_DEG:.2f}° + slack")
