"""One-shot CAN-path rotor validation for the single connected node.

Drives a SMALL bounded position move via the CAN_CTRL command path
(the same path tests/integration/hil_motor/test_can.py exercises), then returns to the
start angle. Bounded to the calibrated operating range and a small
delta so it is validation-only. NOT a pytest test — run directly.
"""
import sys, time, pathlib

sys.path.insert(0, str(pathlib.Path(__file__).parent))
from apm32_shell import (  # noqa: E402
    DebugShell, _autodetect_port,
    ANGLE_OP_MIN_DEG, ANGLE_OP_MAX_DEG,
    MOTOR_STATUS_ARRIVED, MOTOR_STATUS_RUNNING, MOTOR_STATUS_ERROR,
)

SMALL_DELTA_DEG = 8.0        # how far to nudge the rotor for validation
SETTLE_TIMEOUT_S = 5.0


def can_move(sh: DebugShell, target_deg: float) -> dict:
    print(f"  -> CAN_CTRL target={target_deg:.2f}deg")
    reply = sh.can("ctrl", int(round(target_deg * 100)), 0)
    if not reply.ok:
        print(f"     CAN_CTRL rejected: {reply.line}")
    t0 = time.monotonic()
    last = sh.status()
    while time.monotonic() - t0 < SETTLE_TIMEOUT_S:
        last = sh.status()
        if last["status"] in (MOTOR_STATUS_ARRIVED, MOTOR_STATUS_ERROR):
            break
        time.sleep(0.1)
    return last


def main() -> int:
    port = _autodetect_port()
    print(f"port: {port}")
    sh = DebugShell(port)
    if not sh.ping(timeout=2.0):
        print("FAIL: no PONG — is this the BUILD_TEST_FIRMWARE image?")
        sh.close(); return 2

    sh.reset_to_idle()
    s0 = sh.status()
    start = s0["angle_x100"] / 100.0
    print(f"start: angle={start:.2f}deg status={s0['status']} "
          f"calib_ok={s0.get('calib_ok')} fault={s0['fault']}")

    if not s0.get("calib_ok"):
        print("WARN: MT6701 not calibrated — closed-loop move may not reach "
              "ARRIVED. Proceeding with a bounded nudge anyway.")

    # Pick a small, in-range target relative to the current angle.
    target = start + SMALL_DELTA_DEG
    if target > ANGLE_OP_MAX_DEG - 1.0:
        target = start - SMALL_DELTA_DEG
    target = max(ANGLE_OP_MIN_DEG + 0.5, min(ANGLE_OP_MAX_DEG - 0.5, target))
    print(f"validation move: {start:.2f} -> {target:.2f} -> {start:.2f} "
          f"(op range [{ANGLE_OP_MIN_DEG}, {ANGLE_OP_MAX_DEG}])")

    out = can_move(sh, target)
    moved = out["angle_x100"] / 100.0
    print(f"  after move : angle={moved:.2f}deg status={out['status']} "
          f"fault={out['fault']} pwm={out.get('pwm')}")

    back = can_move(sh, start)
    home = back["angle_x100"] / 100.0
    print(f"  after return: angle={home:.2f}deg status={back['status']} "
          f"fault={back['fault']} pwm={back.get('pwm')}")

    sh.reset_to_idle()
    sh.close()

    fault = out["fault"] or back["fault"]
    displaced = abs(moved - start)
    print("\n=== RESULT ===")
    print(f"commanded delta : {abs(target - start):.2f}deg")
    print(f"observed displacement at far point: {displaced:.2f}deg")
    print(f"returned to within: {abs(home - start):.2f}deg of start")
    print(f"protection fault during motion: {fault}")
    ok = displaced >= 1.0 and not fault
    print("VALIDATION:", "PASS (rotor moved, no fault)" if ok else
          "INCONCLUSIVE — see above")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
