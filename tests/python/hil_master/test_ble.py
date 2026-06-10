"""L2-B04/B05/B07 — ESP32-C3 master Bluetooth LE checks (over a host BLE radio).

These talk to the gateway over BLE (not UART), so they need a working host
Bluetooth adapter and ``bleak``. On hosts where BLE scanning is blocked
(e.g. macOS privacy sandbox without the right entitlement) the discovery step
returns nothing and every test skips cleanly with guidance — run them from a
Linux/BlueZ host or use the iOS/Web client to validate manually.

Async coroutines are driven with ``asyncio.run`` so no pytest-asyncio plugin is
needed. Each test prints the MEASURED value (discovery latency, negotiated MTU,
re-advertise/reconnect latency) — issue EMBD-21 reporting rule.
"""

from __future__ import annotations

import asyncio

import pytest

pytest.importorskip("bleak", reason="bleak not installed; pip install -r tests/requirements.txt")

from bleak import BleakClient  # noqa: E402

import ble_client as bc  # noqa: E402

pytestmark = [pytest.mark.ble, pytest.mark.hil]

DISCOVERY_BUDGET_S = 5.0       # issue B04: discoverable in < 5 s
MTU_MIN = 247                  # issue B05: >= 247 (target 512)
READVERTISE_BUDGET_S = 5.0     # issue B07: re-advertise within ~5 s of disconnect


def _run(coro):
    return asyncio.run(coro)


@pytest.fixture(scope="module")
def ble_device():
    """Discover the VeryFun gateway once for the connect-based tests."""
    device, _adv, _lat = _run(bc.discover_target(timeout=8.0))
    if device is None:
        pytest.skip(
            "no 'VeryFun BLE' advertiser found over BLE — host radio blocked or "
            "board not advertising. Validate via the iOS/Web client instead.")
    return device


def test_advertising_discoverable() -> None:
    """L2-B04: name 'VeryFun BLE' + service 0xFFE0 discoverable in < 5 s."""
    device, adv, latency = _run(bc.discover_target(timeout=DISCOVERY_BUDGET_S))
    if device is None:
        pytest.skip(
            f"no VeryFun advertiser within {DISCOVERY_BUDGET_S}s — host BLE "
            "scanning may be blocked (macOS privacy). Try a Linux/BlueZ host.")

    name = device.name or (adv.local_name if adv else None)
    adv_uuids = [u.lower() for u in (adv.service_uuids or [])] if adv else []

    print(
        f"\n[B04] MEASURED discovery latency = {latency*1000:.0f} ms "
        f"(budget {DISCOVERY_BUDGET_S*1000:.0f} ms)\n"
        f"      name={name!r}  adv_service_uuids={adv_uuids}")

    assert latency <= DISCOVERY_BUDGET_S, (
        f"discovered in {latency:.2f}s > {DISCOVERY_BUDGET_S}s budget")
    assert name == bc.DEVICE_NAME, (
        f"advertised name {name!r} != {bc.DEVICE_NAME!r}")
    # The firmware puts 0xFFE0 in the adv packet; on some backends scan-response
    # uuids aren't surfaced, so this is a soft check with a clear message.
    assert bc.SVC_UART in adv_uuids, (
        f"0xFFE0 service UUID not in advertisement {adv_uuids} — if the backend "
        "simply doesn't expose adv UUIDs, B05 still confirms it over GATT.")


def test_gatt_characteristics_and_mtu(ble_device) -> None:
    """L2-B05: TX 0xFFE1 (notify) / RX 0xFFE2 (write); MTU negotiated >= 247."""
    async def _check():
        async with BleakClient(ble_device) as client:
            assert client.is_connected, "BLE connect failed"
            # Trigger MTU negotiation / notifications before reading mtu_size.
            notes: list[bytes] = []
            await client.start_notify(bc.CHR_TX, lambda _h, d: notes.append(d))
            await asyncio.sleep(0.3)

            has_svc = bc.has_service(client, bc.SVC_UART)
            tx_props = bc.char_properties(client, bc.CHR_TX)
            rx_props = bc.char_properties(client, bc.CHR_RX)
            mtu = client.mtu_size
            await client.stop_notify(bc.CHR_TX)
            return has_svc, tx_props, rx_props, mtu

    has_svc, tx_props, rx_props, mtu = _run(_check())

    print(
        f"\n[B05] service 0xFFE0 present = {has_svc}\n"
        f"      TX 0xFFE1 properties = {tx_props}\n"
        f"      RX 0xFFE2 properties = {rx_props}\n"
        f"      MEASURED negotiated MTU = {mtu} (min {MTU_MIN}, target 512)")

    assert has_svc, "UART service 0xFFE0 not found on the device"
    assert "notify" in tx_props, f"TX 0xFFE1 is not NOTIFY: {tx_props}"
    assert ("write" in rx_props or "write-without-response" in rx_props), (
        f"RX 0xFFE2 is not writable: {rx_props}")
    # macOS CoreBluetooth may cap below 512; the firmware prefers 512, so a
    # capable central must reach >= 247.
    assert mtu >= MTU_MIN, (
        f"negotiated MTU {mtu} < {MTU_MIN} — host may cap it (e.g. macOS). "
        "Re-run from a host that negotiates the firmware's preferred 512.")


def test_readvertise_and_reconnect(ble_device) -> None:
    """L2-B07: after a disconnect the gateway re-advertises within ~5 s and a
    fresh connect succeeds (advertising watchdog)."""
    async def _cycle():
        # First connect, then drop it.
        async with BleakClient(ble_device) as client:
            assert client.is_connected
        # Measure how quickly it is advertising again.
        device, _adv, latency = await bc.discover_target(
            timeout=READVERTISE_BUDGET_S + 3.0)
        if device is None:
            return None, None
        # Reconnect to prove the watchdog restored a usable link.
        async with BleakClient(device) as client2:
            reconnected = client2.is_connected
        return latency, reconnected

    latency, reconnected = _run(_cycle())

    if latency is None:
        pytest.fail(
            "gateway did NOT re-advertise after disconnect within "
            f"{READVERTISE_BUDGET_S + 3.0}s — advertising watchdog broken.")

    print(
        f"\n[B07] MEASURED re-advertise latency after disconnect = "
        f"{latency*1000:.0f} ms (budget ~{READVERTISE_BUDGET_S*1000:.0f} ms)\n"
        f"      reconnect success = {reconnected}")

    assert reconnected, "re-discovered but could not reconnect"
    assert latency <= READVERTISE_BUDGET_S + 2.0, (
        f"re-advertised in {latency:.2f}s, slower than the ~{READVERTISE_BUDGET_S}s "
        "watchdog target")
