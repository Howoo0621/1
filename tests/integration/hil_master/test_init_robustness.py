"""L2-B06 — initialization robustness of the ESP32-C3 gateway.

The firmware is built so a missing/blank NVS config and a BLE bring-up failure
are both non-fatal: ``app_main`` calls ``config_mgr_init`` (falls back to
defaults), then ``hal_can_init`` / ``hal_uart_init`` unconditionally, and treats
``hal_ble_init`` failure as a logged warning rather than an abort
(``ble_esp32/main/main.c``). So UART + CAN + the heartbeat must keep running
even when BLE never comes up or NVS was wiped.

Forcing a real BLE-stack failure needs a custom build, so this is a MANUAL
test: the operator wipes NVS (``idf.py erase-flash`` then reflash, or
``idf.py erase_flash`` of just the nvs partition) and reboots; the test then
confirms over UART0 that the gateway still boots cleanly, heartbeats, and
answers a query — i.e. the serial/CAN path survived a cleared NVS with no
panic / reboot loop.

Run interactively:  pytest -s -m "manual and hil" -k robustness
"""

from __future__ import annotations

import json
import re

import pytest

from master_console import MasterConsole

pytestmark = [pytest.mark.hil, pytest.mark.manual]

PANIC_RE = re.compile(
    r"Guru Meditation|Backtrace:|abort\(\) was called|assert failed|"
    r"register dump|CORRUPT HEAP")


def _prompt(request: pytest.FixtureRequest, msg: str) -> None:
    capman = request.config.pluginmanager.getplugin("capturemanager")
    try:
        if capman is not None:
            with capman.global_and_fixture_disabled():
                input(f"\n>>> {msg}\n    press <Enter> when done ")
        else:
            input(f"\n>>> {msg}\n    press <Enter> when done ")
    except EOFError:
        pytest.skip("B06 needs an interactive terminal (run with `pytest -s`).")


def test_survives_cleared_nvs(master: MasterConsole,
                              request: pytest.FixtureRequest) -> None:
    _prompt(request,
            "Wipe NVS and reboot the gateway:\n"
            "      cd ble_esp32 && idf.py erase-flash && idf.py flash\n"
            "    (or erase just the nvs partition). Let it boot, keep UART0 "
            "connected.")

    # 1) Clean boot: banner present, no panic in the early window.
    boot = master.read_lines(8.0)
    panics = [ln for ln in boot if PANIC_RE.search(ln)]
    banner = [ln for ln in boot if re.search(r"Gateway \(ESP32-C3\) Started", ln)]

    # 2) UART/CAN path alive: heartbeat still emitted with defaults.
    alive = master.wait_for(r'"status":\s*"gateway_alive"', timeout=8.0)

    # 3) Command path alive: query still answered.
    master.send('{"action":"query"}')
    queried = master.wait_for(r'"status":\s*"queried"', timeout=4.0)

    print(
        f"\n[B06] after NVS wipe: banner_seen={bool(banner)} "
        f"panic_markers={len(panics)} heartbeat={'yes' if alive else 'no'} "
        f"query={'yes' if queried else 'no'}")

    assert not panics, f"panic / reboot markers after NVS wipe: {panics[:3]}"
    assert alive is not None, (
        "no gateway_alive after NVS wipe — the UART/CAN path did NOT survive a "
        "cleared config (robustness regression).")
    assert queried is not None, "query not answered after NVS wipe"

    obj = json.loads(re.search(r"\{.*\}", queried).group(0))
    assert obj.get("id") == 0 and obj.get("status") == "queried"
