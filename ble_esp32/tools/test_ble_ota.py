"""
BLE OTA Test Script for ESP32-C3 Gateway
Usage: python tools/test_ble_ota.py [firmware.bin] [chunk_size]
"""
import sys, asyncio, os
from bleak import BleakClient, BleakScanner

CHR_TX  = "0000ffe1-0000-1000-8000-00805f9b34fb"
CHR_RX  = "0000ffe2-0000-1000-8000-00805f9b34fb"
CHR_OTA = "0000ffe3-0000-1000-8000-00805f9b34fb"

ota_done = ota_failed = False
ack_received = asyncio.Event()
current_ack_offset = 0

def on_notify(sender, data):
    global ota_done, ota_failed, current_ack_offset
    msg = data.decode('utf-8', errors='ignore').strip()
    print(f"  <- {msg}")
    if msg.startswith("OTA_DONE"): ota_done = True; print("\n[SUCCESS]")
    elif msg.startswith("OTA_FAIL"): ota_failed = True
    elif msg.startswith("ACK:"):
        current_ack_offset = int(msg.split(":")[2])
        ack_received.set()

async def run(fw_path, chunk_size):
    with open(fw_path, "rb") as f: firmware = f.read()
    total = len(firmware)
    print(f"Firmware: {fw_path} ({total} bytes, {total/1024:.1f} KB)\n")

    print("Scanning for 'VeryFun BLE'...")
    devices = await BleakScanner.discover(timeout=10.0)
    target = next((d for d in devices if d.name and "VeryFun" in d.name), None)
    if not target: print("ERROR: not found!"); return

    async with BleakClient(target, timeout=30) as client:
        print(f"Connected to {target.name}\n")
        await client.start_notify(CHR_TX, on_notify)

        # Query actual MTU
        mtu = client.mtu_size
        print(f"Negotiated MTU: {mtu} bytes")
        # ATT overhead = 3 bytes, max write = MTU - 3
        actual_chunk = min(chunk_size, mtu - 3)
        print(f"Using chunk size: {actual_chunk} bytes\n")

        # Phase 1: OTA_START
        print(f"Phase 1: OTA_START:{total}")
        await client.write_gatt_char(CHR_RX, f"OTA_START:{total}\n".encode())
        await asyncio.sleep(0.5)
        if ota_failed: print("[FAIL] rejected"); return

        # Phase 2: chunks
        print("Phase 2: sending chunks...")
        offset = n = last_pct = 0
        while offset < total and not ota_done and not ota_failed:
            chunk = firmware[offset:offset+actual_chunk]
            ack_received.clear()  # Clear BEFORE write to avoid race condition
            await client.write_gatt_char(CHR_OTA, chunk, response=True)
            try: await asyncio.wait_for(ack_received.wait(), timeout=10.0)
            except: print(f"\n[FAIL] ACK timeout at offset {offset}"); return
            offset = current_ack_offset; n += 1
            pct = int(offset * 100 / total)
            if pct != last_pct and pct % 10 == 0: print(f"  {pct}%"); last_pct = pct

        await asyncio.sleep(3)
        print("\n=== PASSED ===" if ota_done else "\n=== FAILED ===")

def main():
    fw = sys.argv[1] if len(sys.argv) > 1 else "build/BLE_MAIN_CONTROLLER.bin"
    cs = int(sys.argv[2]) if len(sys.argv) > 2 else 1460
    if not os.path.exists(fw): print(f"ERROR: {fw} not found"); return
    print("=== BLE OTA Test ===\n")
    asyncio.run(run(fw, cs))

if __name__ == "__main__": main()
