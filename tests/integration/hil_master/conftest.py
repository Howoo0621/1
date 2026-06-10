"""
Pytest fixtures for the ESP32-C3 master/gateway HIL suite.

The serial-console harness itself lives in master_console.py (uniquely named
so this suite can be collected together with hil_motor).

Fixtures
--------
master : MasterConsole
    Live serial connection to the master's UART0. Port resolution order:
    ``MASTER_PORT`` env var, else the first plausible USB-serial device that is
    NOT the known APM32 WCH bridge. Tests skip cleanly if none is found.
"""

from __future__ import annotations

import pytest

from master_console import MasterConsole, _autodetect_port


@pytest.fixture(scope="session")
def master() -> MasterConsole:
    port = _autodetect_port()
    con = MasterConsole(port)
    # Sanity-check there is actually a live master: it should emit a periodic
    # gateway_alive report within a couple of report intervals.
    if con.wait_for(r'"status":\s*"gateway_alive"', timeout=8.0) is None:
        con.close()
        pytest.exit(
            f"No 'gateway_alive' seen on {port}. Is the ESP32-C3 master flashed, "
            "powered, and is this its UART0 console? (override with MASTER_PORT)",
            returncode=2,
        )
    yield con
    con.close()
