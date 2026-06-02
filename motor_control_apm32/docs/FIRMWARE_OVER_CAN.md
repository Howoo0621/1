# Firmware-over-CAN update (CAN bootloader)

APM32 slave applications can be updated **in the field over the CAN bus**, driven
from the ESP32-C3 master's UART — no SWD probe needed once the bootloader is
installed. This document describes the architecture, the wire protocol, and how
to use it.

> **Operators:** for the hands-on, step-by-step runbook on flashing one board or
> the whole bus, see [`FLASHING_ALL_BOARDS_OVER_CAN.md`](FLASHING_ALL_BOARDS_OVER_CAN.md).
> The document below is the architecture/protocol reference behind it.

> **Status / testing:** the protocol state machine is covered by host unit tests
> (`motor_control_apm32/tests/host_ota`, 16/16). The bootloader and the relinked application **build
> and fit** (bootloader 5.8 KB / 16 KB; app 21.8 KB / 111 KB). The end-to-end
> CAN transfer has **not** been hardware-validated in this dev environment (no
> CAN interface on the build host, and the ESP32-C3 master cannot be flashed
> here). Validate the boot→app jump and a real transfer on hardware before
> relying on it in production.

## Flash layout (APM32F103CB, 128 KB)

| Region | Address | Size | Contents |
|--------|---------|------|----------|
| Bootloader | `0x08000000` | 16 KB | CAN receiver, never updated over CAN |
| Application | `0x08004000` | 111 KB | the image transferred over CAN |
| Calibration | `0x0801FC00` | 1 KB | MT6701 map, **preserved** across updates |

Single source of truth: `motor_control_apm32/common/ota_layout.h`.

## Components

| Piece | Path | Role |
|-------|------|------|
| Protocol state machine | `motor_control_apm32/common/ota_protocol.{c,h}` | pure-C, HAL-independent receive logic + CRC32; shared by the bootloader and the host tests |
| Bootloader | `motor_control_apm32/bootloader/` | wires the protocol to FMC flash + CAN; decides app-vs-update at boot |
| Application hooks | `motor_control_apm32/GPIO_Toggle` (`WITH_BOOTLOADER`) | linked at `0x08004000`, sets `VTOR`, handles the reboot-to-bootloader CAN command |
| Master bridge | `ble_esp32/main/app/ota.c` | XMODEM-1K over UART → CAN OTA frames |
| Host tool | `motor_control_apm32/tools/ota_flash.py` | sends the header + XMODEM-1K image to the master |
| Combined SWD flash | `motor_control_apm32/tools/flash_bootloader_and_app.command` | first-time install of bootloader + app |
| Host unit tests | `motor_control_apm32/tests/host_ota/` | exercises the protocol in software |

## Boot decision

On reset the bootloader:

1. Reads **BKP_DR1**. If it holds the magic `0xB007` (the app was told to update),
   it clears it and stays in the bootloader waiting for a transfer. BKP survives
   the soft reset, so the trigger is reliable.
2. Else checks the application's reset vector (`0x08004000`): initial SP in RAM,
   reset PC in the app region with the Thumb bit set. If **invalid** (e.g. a
   half-finished update), it stays in the bootloader — a bad image always comes
   back here for recovery.
3. Else listens ~300 ms for any OTA frame (lets a master force recovery on a
   healthy node), then **jumps to the application** if none arrives.

A fast LED blink (PB2, ~5 Hz) indicates the bootloader is running/waiting.

## CAN wire protocol

Requests (master→slave) on standard id **`0x7DD`**; responses on **`0x7DE`**.
Well clear of the motor protocol (`0x000` commands, `0x001-0x006` feedback,
`0x100+id` events). CRC-32 = poly `0xEDB88320` (same as calibration storage).

| Op | byte[0] | Payload | Reply |
|----|---------|---------|-------|
| PING  | `0xA4` | `[1]=node` | PONG `0x52 node ver state` |
| START | `0xA0` | `[1]=node` `[2..5]=size LE32` | ACK `0x50 0xA0 seq` (erases app) / NAK |
| DATA  | `0xA1` | `[1]=seq8` `[2..7]=≤6 data bytes` | ACK `0x50 0xA1 nextseq` / NAK `0x51 0xA1 err exp` |
| END   | `0xA2` | `[1..4]=crc32 LE32` | DONE `0x53 node` / NAK on size/CRC |
| GO    | `0xA3` | — | ACK, then the node jumps to the new app |

Transfer is **stop-and-wait** with a rolling 8-bit sequence: the master sends one
DATA frame and waits for its ACK before the next. A dropped frame → timeout →
resend; a duplicate (lost ACK) is re-ACKed without re-writing flash. The slave
programs flash word-by-word as bytes arrive and pads a partial final word with
`0xFF`. Bad final CRC forces a fresh START (re-erase) before any retry.

Only one node updates at a time: START is addressed to a specific node id, so
other powered nodes ignore the session and avoid ACK collisions.

## Usage

### One-time install (per board, over SWD)

```bash
# Build the app (WITH_BOOTLOADER=ON is the default) and the bootloader, then
# flash both at once:
cmake --build motor_control_apm32/GPIO_Toggle/build-gcc
./motor_control_apm32/tools/flash_bootloader_and_app.command
```

### Field update (over CAN, via the master's UART)

```bash
# image must be the application .bin built with WITH_BOOTLOADER=ON (0x08004000)
motor_control_apm32/tools/ota_flash.py --port /dev/cu.usbserial-XXXX --node 2 \
    motor_control_apm32/GPIO_Toggle/build-gcc/motor_control_apm32.bin
```

Or drive the master directly: send the host line `OTA,<node>,<size>,<crc32hex>`
followed by an XMODEM-1K transfer of the `.bin`. The master reports progress as
JSON (`{"ota":"start|xfer|progress|done|error", ...}`); the `progress` frames go
out over BLE only (the UART carries the binary XMODEM stream during transfer).

The master also exposes the **reboot-into-bootloader** step on its own: a CONFIG
CAN frame with `ext_cmd = 0xB0` (`CAN_CONFIG_CMD_REBOOT_BOOTLOADER`) makes the
running application set the BKP magic and `SYSRESETREQ` into the bootloader.

## Recovery

- A node with an invalid/half-written app **stays in the bootloader** and keeps
  answering PING, so re-running `ota_flash.py` recovers it — no SWD needed.
- If both halves are lost (e.g. bootloader corrupted), reinstall over SWD with
  `motor_control_apm32/tools/flash_bootloader_and_app.command`.
- The 1 KB calibration page is never erased by an update, so calibration
  survives.

## Building a standalone (no-bootloader) image

For bench work without the bootloader, configure the app with
`-DWITH_BOOTLOADER=OFF`: it links at `0x08000000`, skips the `VTOR` relocation
and the reboot command, and is flashed directly by `probe_and_flash.command`.
