"""BLE helpers for the ESP32-C3 master HIL tests (B04/B05/B07).

Thin async wrappers over ``bleak`` plus the gateway's GATT identity constants.
Uniquely named (not ``conftest``) so the suite collects alongside hil_motor.

Firmware source of truth (``ble_esp32/main/hal/hal_ble_esp32.c``):
  device name "VeryFun BLE"; service 0xFFE0; TX char 0xFFE1 (NOTIFY);
  RX char 0xFFE2 (WRITE | WRITE_NO_RSP); preferred ATT MTU 512.
The advertising packet carries both the complete name and the 0xFFE0 uuid16.
"""

from __future__ import annotations

import asyncio

from bleak import BleakClient, BleakScanner

DEVICE_NAME = "VeryFun BLE"
NAME_PREFIX = "VeryFun"

# 16-bit GATT UUIDs expand to the Bluetooth base 128-bit form (lowercase).
SVC_UART = "0000ffe0-0000-1000-8000-00805f9b34fb"
CHR_TX = "0000ffe1-0000-1000-8000-00805f9b34fb"   # device -> host, NOTIFY
CHR_RX = "0000ffe2-0000-1000-8000-00805f9b34fb"   # host -> device, WRITE


async def discover_target(timeout: float = 5.0):
    """Scan and return (device, adv_data, latency_s) for the first VeryFun
    advertiser, stopping the moment it appears so latency is meaningful.
    Returns (None, None, None) on timeout."""
    loop = asyncio.get_event_loop()
    hit: dict = {}
    seen = asyncio.Event()
    start = loop.time()

    def _cb(device, adv):
        name = device.name or (adv.local_name if adv else None)
        if name and NAME_PREFIX in name and "device" not in hit:
            hit["device"] = device
            hit["adv"] = adv
            hit["latency"] = loop.time() - start
            seen.set()

    scanner = BleakScanner(detection_callback=_cb)
    await scanner.start()
    try:
        try:
            await asyncio.wait_for(seen.wait(), timeout=timeout)
        except asyncio.TimeoutError:
            pass
    finally:
        await scanner.stop()
    return hit.get("device"), hit.get("adv"), hit.get("latency")


def char_properties(client: BleakClient, char_uuid: str) -> list[str]:
    """Return the GATT property list for a characteristic, or [] if absent."""
    for service in client.services:
        for chr in service.characteristics:
            if chr.uuid.lower() == char_uuid:
                return [p.lower() for p in chr.properties]
    return []


def has_service(client: BleakClient, svc_uuid: str) -> bool:
    return any(s.uuid.lower() == svc_uuid for s in client.services)
