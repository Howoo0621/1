"""Quick connectivity / version smoke checks."""

import pytest

from apm32_shell import DebugShell

pytestmark = pytest.mark.smoke


def test_ping(shell: DebugShell) -> None:
    assert shell.ping(), "PING/PONG handshake failed"


def test_status_fields_present(shell: DebugShell) -> None:
    s = shell.status()
    required = {"status", "pwm", "angle_x100", "fault",
                "over", "stall", "timeout", "state", "uptime_ms",
                "raw", "calib_ok", "sensor_err"}
    missing = required - s.keys()
    assert not missing, f"STATUS missing fields: {missing}\nfull: {s}"


def test_sensor_alive(shell: DebugShell) -> None:
    s = shell.status()
    assert s["sensor_err"] < 5, (
        f"MT6701 sensor error counter is {s['sensor_err']} at startup — "
        "check I2C/SSI wiring, pull-ups, magnet position.")
