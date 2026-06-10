"""
Pytest fixtures for the APM32F103 slave HIL suite.

The serial-shell harness itself lives in apm32_shell.py (uniquely named so
this suite can be collected together with hil_master).

Fixtures
--------
shell : DebugShell
    Live serial connection bound to the first /dev/cu.wchusbserial*
    device (override via APM32_PORT). Each test is given a clean fault
    state via FAULT_CLR + STOP at session start.
"""

from __future__ import annotations

import pytest

from apm32_shell import DebugShell, _autodetect_port


@pytest.fixture(scope="session")
def shell() -> DebugShell:
    port = _autodetect_port()
    sh = DebugShell(port)
    # Sanity-check the firmware was built with -DBUILD_TEST_FIRMWARE=ON.
    if not sh.ping(timeout=2.0):
        sh.close()
        pytest.exit(
            f"No PONG from {port}. Did you flash a build with "
            "-DBUILD_TEST_FIRMWARE=ON? Did you connect PA9/PA10/GND to "
            "the WCH USB-UART?",
            returncode=2,
        )
    yield sh
    sh.reset_to_idle()
    sh.close()


@pytest.fixture(autouse=True)
def _clean_state(shell: DebugShell):
    """Each test starts with no latched fault and motor stopped."""
    shell.reset_to_idle()
    yield
    shell.reset_to_idle()
