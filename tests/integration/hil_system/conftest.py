"""Fixtures for the dual-board system HIL suite (EMBD-22, L3 + L4).

Drives the whole chain through the ESP32-C3 gateway and observes its UART0 JSON.
Reuses the hil_master console (``MasterConsole``) via the sibling suite on the
import path.

NOTE: this suite and ``hil_master`` both own the gateway's single UART0, so do
not run them in the same pytest invocation — run ``pytest hil_system`` on the
dual-board bench. The ``gateway`` fixture skips cleanly if the port is busy or
no gateway answers.
"""

from __future__ import annotations

import pathlib
import sys

import pytest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "hil_master"))

from master_console import MasterConsole, _autodetect_port   # noqa: E402
from system_helpers import SystemGateway                     # noqa: E402


@pytest.fixture(scope="session")
def gateway() -> SystemGateway:
    """Live gateway console wrapped as a SystemGateway. Skips if absent/busy."""
    port = _autodetect_port()
    try:
        con = MasterConsole(port)
    except Exception as exc:  # serial busy (hil_master holds it?) / perms
        pytest.skip(f"cannot open gateway UART {port}: {exc} — run hil_system "
                    "on its own (it shares UART0 with hil_master).")
    if con.wait_for(r'"status":\s*"gateway_alive"', timeout=8.0) is None:
        con.close()
        pytest.skip(
            f"no 'gateway_alive' on {port} — flash/power the ESP32-C3 gateway "
            "and connect its UART0 (override with MASTER_PORT).")
    gw = SystemGateway(con)
    yield gw
    con.close()


@pytest.fixture(scope="session")
def nodes(gateway: SystemGateway) -> list[int]:
    """Enumerated APM32 node ids on the bus (sorted). Skips if none answer."""
    found = gateway.query_nodes(timeout=5.0)
    if not found:
        pytest.skip(
            "no APM32 nodes answered over CAN — connect at least one slave on "
            "the 50 kbit/s bus (120 Ω terminators both ends).")
    return sorted(found)
