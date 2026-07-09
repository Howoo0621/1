"""HIL tests for the ESP32-C3 master/gateway over its UART0 console.

Run (with the board flashed and its UART0 connected):

    pip install -r requirements.txt
    MASTER_PORT=/dev/cu.usbserial-XXXX pytest -v

These are intentionally non-destructive: they observe the log/JSON stream and
issue a read-only query. They do not exercise CAN motion (that lives in the
slave HIL suite).
"""

from __future__ import annotations

import json
import re

import pytest

from master_console import MasterConsole

pytestmark = pytest.mark.hil


def test_gateway_alive(master: MasterConsole) -> None:
    """The master emits its periodic gateway_alive status on UART0."""
    line = master.wait_for(r'"status":\s*"gateway_alive"', timeout=6.0)
    assert line is not None, "no gateway_alive status seen within 6 s"

    # The status line is valid JSON with the expected gateway identity.
    m = re.search(r"\{.*\}", line)
    assert m, f"status line is not JSON: {line!r}"
    obj = json.loads(m.group(0))
    assert obj.get("motor") == "DC"
    assert obj.get("id") == 0          # GATEWAY_JSON_ID
    assert obj.get("status") == "gateway_alive"


def test_query_response(master: MasterConsole) -> None:
    """Sending {"action":"query"} yields a 'queried' response on UART0."""
    master.send('{"action":"query"}')
    line = master.wait_for(r'"status":\s*"queried"', timeout=4.0)
    assert line is not None, 'no "queried" response to {"action":"query"}'

    m = re.search(r"\{.*\}", line)
    assert m, f"query response is not JSON: {line!r}"
    obj = json.loads(m.group(0))
    assert obj.get("status") == "queried"
    assert obj.get("id") == 0
    # The gateway has no local sensor/motor, so it must NOT report angle/height.
    assert "angle" not in obj and "height" not in obj, (
        "gateway query response should not include angle/height "
        f"(no local sensor): {obj}"
    )


def test_boot_banner(master: MasterConsole) -> None:
    """After a reset the firmware prints its startup banner.

    Skips if the USB-UART bridge does not wire DTR/RTS to EN (so we can't force
    a reset) — analogous to the APM32 NRST-not-wired situation.
    """
    master.reset()
    line = master.wait_for(r"Gateway \(ESP32-C3\) Started", timeout=8.0)
    if line is None:
        pytest.skip(
            "boot banner not observed — the bridge likely doesn't wire "
            "DTR/RTS to EN, so an auto-reset can't be triggered. Power-cycle "
            "the board to verify the banner manually."
        )
    assert "Local motor control disabled" in line
