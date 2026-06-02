#!/usr/bin/env python3
"""
Firmware-over-CAN flasher: push an APM32 slave application image to a node
through the ESP32-C3 master over its UART.

The master reboots the target slave into its CAN bootloader and relays the
image to it over CAN (see motor_control_apm32/common/ota_protocol.h and
ble_esp32/main/app/ota.c). This tool speaks the host side: it sends the
"OTA,<node>,<size>,<crc32hex>" header line, then an XMODEM-1K transfer of the
raw .bin.

Usage:
    motor_control_apm32/tools/ota_flash.py --port /dev/cu.usbserial-XXXX --node 2 \
        motor_control_apm32/app/build-gcc/motor_control_apm32.bin

Flashing the whole bus is a loop over --node; see the operator runbook
motor_control_apm32/docs/FLASHING_ALL_BOARDS_OVER_CAN.md.

Notes:
  * Pass the APPLICATION .bin built with WITH_BOOTLOADER=ON (linked at
    0x08004000). Do NOT send the bootloader or a standalone 0x08000000 image.
  * Requires pyserial (in the apm32-dev conda env).
"""
import argparse
import binascii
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


def xmodem_send(ser, image: bytes):
    """XMODEM-1K send. The receiver (master) initiates with 'C'."""
    # Wait for the receiver to request CRC mode.
    t0 = time.time()
    while True:
        c = ser.read(1)
        if c and c[0] == CRC_C:
            break
        if time.time() - t0 > 15:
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

    print()
    # End of transmission.
    for _ in range(10):
        ser.write(bytes([EOT]))
        ser.flush()
        resp = ser.read(1)
        if resp and resp[0] == ACK:
            return
    raise IOError("EOT not ACKed")


def main():
    ap = argparse.ArgumentParser(description="Flash an APM32 slave over CAN via the ESP32 master.")
    ap.add_argument("image", help="application .bin (built with WITH_BOOTLOADER=ON, linked at 0x08004000)")
    ap.add_argument("--port", required=True, help="master UART, e.g. /dev/cu.usbserial-XXXX")
    ap.add_argument("--node", type=int, required=True, help="target node id (1-6)")
    ap.add_argument("--baud", type=int, default=115200)
    args = ap.parse_args()

    with open(args.image, "rb") as f:
        image = f.read()
    if not image:
        sys.exit("empty image")
    crc = binascii.crc32(image) & 0xFFFFFFFF

    print(f"image  : {args.image}")
    print(f"size   : {len(image)} bytes")
    print(f"crc32  : 0x{crc:08x}")
    print(f"node   : {args.node}")

    # Open WITHOUT asserting DTR/RTS. The bench master is on a CH340 wired
    # TX/RX/GND only (no auto-reset); asserting the control lines on open can
    # disturb it. Deasserting both is also the harmless "run, don't reset" state
    # on a normal ESP auto-reset adapter, so this is safe everywhere.
    ser = serial.Serial()
    ser.port = args.port
    ser.baudrate = args.baud
    ser.timeout = 1.0
    ser.dtr = False
    ser.rts = False
    ser.open()
    time.sleep(0.2)
    ser.reset_input_buffer()

    header = f"OTA,{args.node},{len(image)},{crc:08x}\n"
    print(f"-> {header.strip()}")
    ser.write(header.encode())
    ser.flush()

    # The master prints a JSON 'start', reboots+pings the target, then begins
    # XMODEM (sends 'C'). xmodem_send waits for that 'C'.
    try:
        xmodem_send(ser, image)
    except Exception as e:
        print(f"\nTRANSFER FAILED: {e}")
        drain_json(ser, 1.0)
        sys.exit(1)

    # Master verifies CRC on the node, commits, and reports.
    print("waiting for master result...")
    drain_json(ser, 3.0)


if __name__ == "__main__":
    main()
