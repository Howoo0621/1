#!/usr/bin/env python3
"""
Firmware-over-CAN flasher: push APM32 slave firmware to a node through the
ESP32-C3 master over its UART.

Two regions can be updated, and the *entire* firmware can be flashed over CAN:
  * APPLICATION (0x08004000): the master reboots the node into its CAN
    bootloader, which writes the app region. Host header line: "OTA,...".
  * BOOTLOADER (0x08000000): the master puts the running app into
    bootloader-receive mode (CONFIG 0xB2); the app writes its own 16 KB boot
    region, since the bootloader cannot rewrite itself. Header line: "OTABL,...".
Each header is followed by an XMODEM-1K transfer of the raw .bin. See
motor_control_apm32/common/ota_protocol.h and ble_esp32/main/app/ota.c.

Usage:
    # app only (back-compat):
    ota_flash.py --port /dev/cu.usbserial-XXXX --node 2 app.bin
    # app broadcast:
    ota_flash.py --port /dev/cu.usbserial-XXXX --node 255 --app app.bin
    # combined (app first, then bootloader) — the whole firmware over CAN:
    ota_flash.py --port ... --node 2 --app app.bin --bootloader dc_motor_bootloader.bin
    # bootloader only:
    ota_flash.py --port ... --node 2 --bootloader dc_motor_bootloader.bin

Flashing the whole bus is a loop over --node; see the operator runbook
docs/FLASHING_ALL_BOARDS_OVER_CAN.md.

Notes:
  * The APPLICATION .bin must be built with WITH_BOOTLOADER=ON (linked at
    0x08004000). The BOOTLOADER .bin is dc_motor_bootloader.bin (0x08000000,
    <= 16 KB). Do not cross them.
  * DANGER (bootloader update): from START until the new image is verified the
    node has no valid bootloader — a power loss in that window bricks it (SWD
    recovery only). Keep power stable; in a combined update the app is flashed
    first so a botched bootloader phase is still recoverable while the app runs.
  * Requires pyserial (in the apm32-dev conda env).
  * Each header is preceded by a newline flush so a prior aborted transfer
    cannot leave the master's line buffer wedged and eat this command
    (see flush_master_line_buffer).
"""
import argparse
import binascii
import json
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("pyserial not found — `conda activate apm32-dev` or `pip install pyserial`")

SOH, STX, EOT, ACK, NAK, CAN, CRC_C = 0x01, 0x02, 0x04, 0x06, 0x15, 0x18, 0x43


def crc16_ccitt(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else (crc << 1) & 0xFFFF
    return crc


def flush_master_line_buffer(ser):
    """Clear any partial command stuck in the master's UART line buffer.

    The master accumulates UART bytes into a fixed-size line buffer until a
    newline arrives. A *previous* aborted transfer can leave raw XMODEM bytes
    in it with no trailing newline, leaving the buffer full so the master
    silently eats the next 'OTA,'/'OTABL,' header (the symptom is a phantom
    "block 1 not ACKed": the host mistakes a 'C' in the master's diagnostic
    chatter for the XMODEM start and sends data nobody is reading).

    Sending a couple of newlines terminates that stale line — the master
    discards it as an unknown command and resets the buffer — so the header
    that follows is parsed cleanly. Then drop whatever the master echoed back.
    """
    ser.write(b"\n\n")
    ser.flush()
    time.sleep(0.3)
    ser.reset_input_buffer()


def drain_json(ser, seconds: float):
    """Print any text the master emits (JSON status) for `seconds`."""
    end = time.time() + seconds
    buf = b""
    while time.time() < end:
        chunk = ser.read(256)
        if chunk:
            buf += chunk
    for line in buf.split(b"\n"):
        line = line.strip()
        if line:
            print("  master:", line.decode("utf-8", "replace"))


def wait_for_region_result(ser, transfer_key: str, region: str, timeout: float = 16.0):
    """Require both the OTA transfer result and its post-reset synchronization."""
    deadline = time.time() + timeout
    transfer_done = False
    line_buf = bytearray()

    while time.time() < deadline:
        chunk = ser.read(256)
        if not chunk:
            continue
        line_buf.extend(chunk)
        while b"\n" in line_buf:
            raw, _, remainder = line_buf.partition(b"\n")
            line_buf = bytearray(remainder)
            text = raw.strip().decode("utf-8", "replace")
            if not text:
                continue
            print("  master:", text)
            try:
                event = json.loads(text)
            except json.JSONDecodeError:
                continue

            transfer_status = event.get(transfer_key)
            if transfer_status == "error":
                raise RuntimeError(f"master reported {transfer_key} failure: {text}")
            if transfer_status == "done":
                transfer_done = True

            if event.get("ota_post_sync") == "error" and event.get("region") == region:
                raise RuntimeError(f"post-OTA synchronization failed: {text}")
            if event.get("ota_post_sync") == "done" and event.get("region") == region:
                if not transfer_done:
                    raise RuntimeError("post-OTA synchronization completed before transfer result")
                return

    missing = "transfer result and post-sync" if not transfer_done else "post-sync"
    raise TimeoutError(f"timed out waiting for {region} {missing}")


def xmodem_send(ser, image: bytes, abort_after_bytes: int = 0):
    """XMODEM-1K send. The receiver (master) initiates with 'C'."""
    # Wait for the receiver to request CRC mode.
    t0 = time.time()
    prestart = b""
    line_buf = bytearray()
    while True:
        c = ser.read(1)
        if c:
            b = c[0]
            if b == CRC_C and not line_buf:
                break
            prestart += c
            if b in (ord("\n"), ord("\r")):
                line = bytes(line_buf).strip()
                line_buf.clear()
                if line:
                    text = line.decode("utf-8", "replace")
                    if '"ota":"error"' in text or '"otabl":"error"' in text:
                        raise RuntimeError(f"master refused transfer: {text}")
            else:
                line_buf.append(b)
        if time.time() - t0 > 15:
            for line in prestart.split(b"\n"):
                line = line.strip()
                if line:
                    print("  master:", line.decode("utf-8", "replace"))
            raise TimeoutError("master never sent 'C' (XMODEM start)")

    block = 1
    pos = 0
    total = len(image)
    while pos < total:
        chunk = image[pos:pos + 1024]
        if len(chunk) <= 128:
            pkt_data = chunk + b"\x1a" * (128 - len(chunk))
            header = bytes([SOH, block & 0xFF, 0xFF - (block & 0xFF)])
        else:
            pkt_data = chunk + b"\x1a" * (1024 - len(chunk))
            header = bytes([STX, block & 0xFF, 0xFF - (block & 0xFF)])
        crc = crc16_ccitt(pkt_data)
        packet = header + pkt_data + bytes([(crc >> 8) & 0xFF, crc & 0xFF])

        for attempt in range(10):
            ser.write(packet)
            ser.flush()
            resp = ser.read(1)
            if resp and resp[0] == ACK:
                break
            if resp and resp[0] == CAN:
                raise IOError("master cancelled the transfer")
            # NAK or timeout -> resend
        else:
            raise IOError(f"block {block} not ACKed after 10 tries")

        pos += len(chunk)
        block += 1
        pct = 100 * pos // total
        print(f"\r  xmodem: {pos}/{total} bytes ({pct}%)", end="", flush=True)
        if abort_after_bytes and pos >= abort_after_bytes:
            ser.write(bytes([CAN, CAN]))
            ser.flush()
            raise IOError(f"aborted after {pos} bytes for fault injection")

    print()
    # End of transmission.
    for _ in range(10):
        ser.write(bytes([EOT]))
        ser.flush()
        resp = ser.read(1)
        if resp and resp[0] == ACK:
            return
    raise IOError("EOT not ACKed")


BOOT_REGION_SIZE = 16 * 1024   # bootloader region; an OTABL image must fit it
APP_SLOT_SIZE = 54 * 1024      # active/staging slot size in the v3 layout
NODE_MIN = 1
NODE_MAX = 6
APP_BROADCAST_NODE = 255


def flash_region(ser, prefix: str, node: int, image: bytes, label: str,
                 corrupt_end_crc: bool = False, abort_after_bytes: int = 0):
    """Run one region transfer: send the '<prefix>,...' header then XMODEM the
    image. prefix is 'OTA' (app) or 'OTABL' (bootloader). Exits on failure."""
    crc = binascii.crc32(image) & 0xFFFFFFFF
    wire_crc = (crc ^ 0x00000001) if corrupt_end_crc else crc
    print(f"\n=== {label} ===")
    print(f"size   : {len(image)} bytes")
    print(f"crc32  : 0x{crc:08x}")
    if corrupt_end_crc:
        print(f"wire crc32 (intentional bad END CRC): 0x{wire_crc:08x}")
    print(f"node   : {node}")

    # Flush any partial line left by a prior aborted transfer, otherwise the
    # master may eat this header (see flush_master_line_buffer).
    flush_master_line_buffer(ser)
    header = f"{prefix},{node},{len(image)},{wire_crc:08x}\n"
    print(f"-> {header.strip()}")
    ser.write(header.encode())
    ser.flush()

    # The master prints a JSON 'start', enters update mode + pings the target,
    # then begins XMODEM (sends 'C'). xmodem_send waits for that 'C'.
    try:
        xmodem_send(ser, image, abort_after_bytes=abort_after_bytes)
    except Exception as e:
        print(f"\nTRANSFER FAILED ({label}): {e}")
        drain_json(ser, 1.0)
        sys.exit(1)

    # Master verifies CRC, waits for the reset node to re-enumerate, restores
    # CONFIG, and verifies the running application version.
    print("waiting for master transfer and post-sync results...")
    transfer_key = "ota" if prefix == "OTA" else "otabl"
    region = "app" if prefix == "OTA" else "bootloader"
    try:
        wait_for_region_result(ser, transfer_key, region)
    except Exception as e:
        print(f"POST-TRANSFER FAILED ({label}): {e}")
        sys.exit(1)


def read_bin(path: str, what: str) -> bytes:
    with open(path, "rb") as f:
        data = f.read()
    if not data:
        sys.exit(f"empty {what} image: {path}")
    return data


def main():
    ap = argparse.ArgumentParser(
        description="Flash APM32 slave firmware (app and/or bootloader) over CAN via the ESP32 master.")
    ap.add_argument("image", nargs="?",
                    help="application .bin (back-compat positional; same as --app)")
    ap.add_argument("--app", help="application .bin (WITH_BOOTLOADER=ON, linked at 0x08004000)")
    ap.add_argument("--bootloader", help="bootloader .bin (dc_motor_bootloader.bin, 0x08000000, <= 16 KB)")
    ap.add_argument("--port", required=True, help="master UART, e.g. /dev/cu.usbserial-XXXX")
    ap.add_argument("--node", type=int, required=True,
                    help="target node id (1-6, or 255 for app broadcast)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--corrupt-end-crc", action="store_true",
                    help="fault injection: put a wrong crc32 in the OTA header so END is NAKed")
    ap.add_argument("--abort-after-bytes", type=int, default=0,
                    help="fault injection: cancel XMODEM after at least this many image bytes were sent")
    args = ap.parse_args()

    app_path = args.app or args.image
    boot_path = args.bootloader
    if not app_path and not boot_path:
        ap.error("nothing to flash: give an app image (positional or --app) and/or --bootloader")
    if args.app and args.image:
        ap.error("pass the app image once: either positional or --app, not both")
    if not (NODE_MIN <= args.node <= NODE_MAX or args.node == APP_BROADCAST_NODE):
        ap.error("node must be 1-6, or 255 for app broadcast")
    if boot_path and args.node == APP_BROADCAST_NODE:
        ap.error("node 255 is app-broadcast only; bootloader OTA must loop single nodes 1-6")
    if args.abort_after_bytes < 0:
        ap.error("--abort-after-bytes must be >= 0")

    app_image = read_bin(app_path, "application") if app_path else None
    boot_image = read_bin(boot_path, "bootloader") if boot_path else None
    if app_image is not None and len(app_image) > APP_SLOT_SIZE:
        sys.exit(f"application image is {len(app_image)} bytes, exceeds the "
                 f"{APP_SLOT_SIZE}-byte staging slot")
    if boot_image is not None and len(boot_image) > BOOT_REGION_SIZE:
        sys.exit(f"bootloader image is {len(boot_image)} bytes, exceeds the "
                 f"{BOOT_REGION_SIZE}-byte boot region")

    if app_image is not None and boot_image is not None:
        print("combined update: app first (recoverable), then bootloader.")
        print("KEEP POWER STABLE during the bootloader phase — a power loss "
              "while the boot region is being written bricks the node (SWD only).")

    # Open WITHOUT asserting DTR/RTS. The bench master is on a CH340 wired
    # TX/RX/GND only (no auto-reset); asserting the control lines on open can
    # disturb it. Deasserting both is also the harmless "run, don't reset" state
    # on a normal ESP auto-reset adapter, so this is safe everywhere.
    ser = serial.Serial()
    ser.port = args.port
    ser.baudrate = args.baud
    # Forwarding one XMODEM-1K block as ~171 stop-and-wait CAN frames at
    # 50 kbps takes ~0.9-1.1 s, so a 1.0 s ACK timeout races the master and
    # the spurious retransmits stalled transfers (the "block 8 wall"). Give
    # the per-block ACK a comfortable margin instead.
    ser.timeout = 3.0
    ser.dtr = False
    ser.rts = False
    ser.open()
    time.sleep(0.2)

    # Order matters: flash the APPLICATION first. After it, the node has a new
    # app + the old (still valid) bootloader — a safe state. Then flash the
    # BOOTLOADER, the only step with a brick window.
    if app_image is not None:
        flash_region(ser, "OTA", args.node, app_image, f"application  {app_path}",
                     corrupt_end_crc=args.corrupt_end_crc,
                     abort_after_bytes=args.abort_after_bytes)
        if boot_image is not None:
            # Let the node finish jumping into the new app before phase B.
            time.sleep(2.0)
    if boot_image is not None:
        flash_region(ser, "OTABL", args.node, boot_image, f"bootloader   {boot_path}",
                     corrupt_end_crc=args.corrupt_end_crc,
                     abort_after_bytes=args.abort_after_bytes)

    print("\ndone.")


if __name__ == "__main__":
    main()
