"""EMBD-22 L4 — acceptance over a real BLE client (phone-equivalent path).

These drive the gateway the way the iOS/Web app does: connect over BLE, write
host commands to the RX characteristic, and read JSON back via TX notifications.
They need a working host BLE radio + ``bleak``; on hosts where scanning is
blocked (macOS privacy sandbox) they skip — validate from a Linux/BlueZ host or
the iOS/Web client.

L4-05 (dual-channel) and L4-06 (disconnect resilience) also open the gateway
UART (``gateway`` fixture) to compare channels / observe the motors after a BLE
drop. Async flows run via ``asyncio.run`` (no pytest-asyncio needed).
"""

from __future__ import annotations

import asyncio
import json
import time

import pytest

pytest.importorskip("bleak", reason="bleak not installed; pip install -r tests/requirements.txt")
from bleak import BleakClient  # noqa: E402

import ble_client as bc  # noqa: E402  (from hil_master, on path via conftest)
from system_helpers import SystemGateway, parse_json_objects, _next_ts  # noqa: E402

pytestmark = [pytest.mark.l4, pytest.mark.ble]


class _Notifier:
    """Accumulates newline-delimited JSON lines from TX notifications."""

    def __init__(self):
        self._buf = ""
        self.lines: list[tuple[float, str]] = []

    def cb(self, _handle, data: bytearray) -> None:
        self._buf += bytes(data).decode("utf-8", errors="replace")
        while "\n" in self._buf:
            line, self._buf = self._buf.split("\n", 1)
            line = line.strip()
            if line:
                self.lines.append((time.monotonic(), line))

    def objects(self) -> list[tuple[float, dict]]:
        out = []
        for t, line in self.lines:
            for obj in parse_json_objects(line):
                out.append((t, obj))
        return out


@pytest.fixture(scope="module")
def ble_device():
    device, _adv, _lat = asyncio.run(bc.discover_target(timeout=8.0))
    if device is None:
        pytest.skip("no 'VeryFun BLE' advertiser found — host BLE blocked or "
                    "gateway not advertising; validate via iOS/Web client.")
    return device


async def _write(client: BleakClient, line: str) -> None:
    await client.write_gatt_char(bc.CHR_RX, (line + "\n").encode("utf-8"),
                                 response=False)


def test_l4_01_connect_and_query(ble_device, nodes: list[int]) -> None:
    """L4-01 (critical): over BLE, {"action":"query"} returns full JSON status
    for every enumerated node."""
    async def _run():
        notifier = _Notifier()
        async with BleakClient(ble_device) as client:
            assert client.is_connected
            await client.start_notify(bc.CHR_TX, notifier.cb)
            await _write(client, '{"action":"query"}')
            await asyncio.sleep(4.0)
            await client.stop_notify(bc.CHR_TX)
        return notifier.objects()

    objs = asyncio.run(_run())
    by_node = {o["id"]: o for _t, o in objs
               if isinstance(o.get("id"), int) and 1 <= o["id"] <= 6
               and o.get("status") in {"standby", "running", "arrived", "error", "sensor_error"}}

    print(f"\n[L4-01] over BLE saw nodes {sorted(by_node)} (expected {nodes})")
    missing = [n for n in nodes if n not in by_node]
    assert not missing, f"BLE query missing node status for {missing}"
    for n in by_node:
        assert "height" in by_node[n], f"node {n} report lacks height: {by_node[n]}"


@pytest.mark.safety
@pytest.mark.motion
def test_l4_04_estop_over_ble(ble_device, nodes: list[int]) -> None:
    """L4-04 (critical/safety): an e-stop sent over BLE halts motion and the
    gateway acknowledges; control is recoverable afterwards."""
    async def _run():
        notifier = _Notifier()
        async with BleakClient(ble_device) as client:
            await client.start_notify(bc.CHR_TX, notifier.cb)
            # Start a long move on every node.
            heights = ["-1"] * 6
            for n in nodes:
                heights[n - 1] = "210"
            await _write(client, ",".join([str(_next_ts())] + heights))
            await asyncio.sleep(1.5)

            t0 = time.monotonic()
            await _write(client, '{"action":"estop"}')
            # Wait (up to 3s) for estop_triggered on the notify channel.
            ack_t = None
            while time.monotonic() - t0 < 3.0:
                for t, o in notifier.objects():
                    if o.get("status") == "estop_triggered":
                        ack_t = t
                        break
                if ack_t:
                    break
                await asyncio.sleep(0.05)
            latency = (ack_t - t0) if ack_t else None

            # Recoverable: a fresh small move is accepted (queue_created).
            await _write(client, ",".join([str(_next_ts())] + ["120"] * 6))
            await asyncio.sleep(1.0)
            recovered = any(o.get("status") == "queue_created"
                            for _t, o in notifier.objects())
            await client.stop_notify(bc.CHR_TX)
        return latency, recovered

    latency, recovered = asyncio.run(_run())
    print(f"\n[L4-04] estop ack over BLE latency="
          f"{latency*1000:.0f} ms" if latency else "\n[L4-04] estop ack NOT seen")
    assert latency is not None, "no estop_triggered over BLE after estop"
    assert recovered, "gateway did not accept a new move after e-stop (not recoverable)"


def test_l4_05_dual_channel_parity(ble_device, gateway: SystemGateway) -> None:
    """L4-05: a status report reaches BLE notify and UART with the same JSON."""
    async def _run():
        notifier = _Notifier()
        async with BleakClient(ble_device) as client:
            await client.start_notify(bc.CHR_TX, notifier.cb)
            await asyncio.sleep(0.3)
            # Inject the query on UART; the gateway mirrors to BOTH channels.
            gateway.query()
            uart = gateway.wait_status("queried", timeout=4.0)
            await asyncio.sleep(1.0)
            await client.stop_notify(bc.CHR_TX)
        ble_queried = [o for _t, o in notifier.objects()
                       if o.get("status") == "queried"]
        return uart, (ble_queried[0] if ble_queried else None)

    uart_obj, ble_obj = asyncio.run(_run())
    print(f"\n[L4-05] UART queried={uart_obj}  BLE queried={ble_obj}")
    assert uart_obj is not None, "no 'queried' on UART"
    assert ble_obj is not None, "no 'queried' on BLE notify (dual-channel broken)"
    assert uart_obj == ble_obj, (
        f"channels disagree: UART {uart_obj} vs BLE {ble_obj}")


@pytest.mark.motion
def test_l4_06_disconnect_resilience(ble_device, gateway: SystemGateway,
                                     nodes: list[int]) -> None:
    """L4-06: after a BLE drop the motors stay safe (no runaway), the gateway
    re-advertises, and a reconnect restores control."""
    async def _disconnect_midmove():
        async with BleakClient(ble_device) as client:
            await _write(client, ",".join([str(_next_ts())] + ["180"] * 6))
            await asyncio.sleep(1.0)
        # Context exit drops the link mid-move.
        return True

    asyncio.run(_disconnect_midmove())

    # Motors must not run away: within the slave command-timeout window every
    # node settles to a non-RUNNING state (arrived/standby/error), observed on UART.
    safe = False
    deadline = time.monotonic() + 10.0
    while time.monotonic() < deadline:
        st = gateway.query_nodes(timeout=2.0)
        if st and all(st.get(n, {}).get("status") != "running" for n in nodes):
            safe = True
            break

    # Re-advertise + reconnect restores control.
    device2, _adv, readv = asyncio.run(bc.discover_target(timeout=8.0))
    reconnected = False
    if device2 is not None:
        async def _recon():
            notifier = _Notifier()
            async with BleakClient(device2) as client:
                await client.start_notify(bc.CHR_TX, notifier.cb)
                await _write(client, '{"action":"query"}')
                await asyncio.sleep(3.0)
                await client.stop_notify(bc.CHR_TX)
            return any(o.get("status") == "queried" or isinstance(o.get("id"), int)
                       for _t, o in notifier.objects())
        reconnected = asyncio.run(_recon())

    print(f"\n[L4-06] motors safe after BLE drop={safe}; re-advertise "
          f"latency={readv*1000:.0f} ms; control restored={reconnected}"
          if readv else
          f"\n[L4-06] motors safe={safe}; did NOT re-advertise")
    assert safe, "a node was still RUNNING after the BLE drop (possible runaway)"
    assert device2 is not None, "gateway did not re-advertise after disconnect"
    assert reconnected, "reconnected but control/query did not resume"
