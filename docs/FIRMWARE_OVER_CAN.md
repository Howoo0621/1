# Firmware-over-CAN update (CAN bootloader)

APM32 slave applications can be updated **in the field over the CAN bus**, driven
from the ESP32-C3 master's UART — no SWD probe needed once the bootloader is
installed. This document describes the architecture, the wire protocol, and how
to use it.

> **Operators:** for the hands-on, step-by-step runbook on flashing one board or
> the whole bus, see [`FLASHING_ALL_BOARDS_OVER_CAN.md`](FLASHING_ALL_BOARDS_OVER_CAN.md).
> The document below is the architecture/protocol reference behind it.

> **Status / testing:** the protocol state machine is covered by host unit tests
> (`tests/host/motor`, 19/19 — including a 16 KB boot-region
> backend). The bootloader and the relinked application **build and fit**
> (bootloader 5.7 KB / 16 KB; app 18 KB / 111 KB). The **app-region** CAN update
> (phase A) has been hardware-validated on all 6 nodes. The **bootloader update
> over CAN** (phase B / `OTABL`, the app writing its own boot region) is **new
> and has NOT been hardware-validated** — the ESP32 master and `ota_flash.py`
> changes could not be exercised in this dev environment (no CAN interface, the
> C3 master cannot be flashed here). Validate phase B on a sacrificial board
> with stable power and an SWD probe attached before relying on it.

## Flash layout (APM32F103CB, 128 KB)

| Region | Address | Size | Contents |
|--------|---------|------|----------|
| Bootloader | `0x08000000` | 16 KB | CAN receiver; updatable over CAN by the app (phase B, below) |
| Application | `0x08004000` | 111 KB | the image transferred over CAN |
| Calibration | `0x0801FC00` | 1 KB | MT6701 map, **preserved** across updates |

Both code regions are field-updatable over CAN — see [Updating the whole firmware](#updating-the-whole-firmware-bootloader--app). Only the very first install (or a brick recovery) needs SWD: a blank chip has nothing running to receive CAN frames.

Single source of truth: `motor_control_apm32/common/ota_layout.h`.

## Components

| Piece | Path | Role |
|-------|------|------|
| Protocol state machine | `motor_control_apm32/common/ota_protocol.{c,h}` | pure-C, HAL-independent receive logic + CRC32; shared by the bootloader, the **app-side bootloader updater**, and the host tests |
| Bootloader | `motor_control_apm32/bootloader/` | wires the protocol to FMC flash + CAN; decides app-vs-update at boot; writes the **app** region |
| Application hooks | `motor_control_apm32/app` (`WITH_BOOTLOADER`) | linked at `0x08004000`, sets `VTOR`, handles the reboot-to-bootloader CAN command (and hands its enumerated node id to the bootloader in `BKP_DR2`) |
| App-side bootloader updater | `motor_control_apm32/app/Source/bootloader_update.c` | the same protocol state machine with a backend pointed at the **boot** region; entered by CONFIG `0xB2`, writes `0x08000000` (the app is the only safe writer for it) |
| Master bridge | `ble_esp32/main/app/ota.c` | XMODEM-1K over UART → CAN OTA frames |
| Host tool | `motor_control_apm32/tools/ota_flash.py` | sends the header + XMODEM-1K image to the master |
| Combined SWD flash | `motor_control_apm32/tools/flash_bootloader_and_app.command` | first-time install of bootloader + app |
| Host unit tests | `tests/host/motor/` | exercises the protocol in software |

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

Application OTA normally updates one node at a time, but START may also use
`node = 0xFF` for an app broadcast. Broadcast PONG/DONE responses also use
`0xFF`, so nodes running the updated protocol put identical response frames on
the CAN bus. Bootloader-region OTA (`OTABL`) remains single-node only.

The bootloader knows its own node id because the application writes its
runtime-enumerated id into backup register `BKP_DR2` just before rebooting into
the bootloader (the id is no longer kept in flash — it re-enumerates on every
power-on). A board whose application never ran (e.g. recovery) has no id in
`BKP_DR2` and falls back to `MY_MOTOR_ID`; a broadcast OTA (`node = 0xFF`) still
reaches it.

## Usage

### One-time install (per board, over SWD)

```bash
# Build the app (WITH_BOOTLOADER=ON is the default) and the bootloader, then
# flash both at once:
cmake --build motor_control_apm32/app/build-gcc
./motor_control_apm32/tools/flash_bootloader_and_app.command
```

### Field update (over CAN, via the master's UART)

```bash
# image must be the application .bin built with WITH_BOOTLOADER=ON (0x08004000)
motor_control_apm32/tools/ota_flash.py --port /dev/cu.usbserial-XXXX --node 2 \
    motor_control_apm32/app/build-gcc/motor_control_apm32.bin

# app broadcast only; use single-node loops for bootloader updates
motor_control_apm32/tools/ota_flash.py --port /dev/cu.usbserial-XXXX --node 255 \
    --app motor_control_apm32/app/build-gcc/motor_control_apm32.bin
```

Or drive the master directly: send the host line `OTA,<node>,<size>,<crc32hex>`
followed by an XMODEM-1K transfer of the `.bin`. The master reports progress as
JSON (`{"ota":"start|xfer|progress|done|error", ...}`); the `progress` frames go
out over BLE only (the UART carries the binary XMODEM stream during transfer).

The master also exposes the **reboot-into-bootloader** step on its own: a CONFIG
CAN frame with `ext_cmd = 0xB0` (`CAN_CONFIG_CMD_REBOOT_BOOTLOADER`) makes the
running application set the BKP magic and `SYSRESETREQ` into the bootloader.

## Updating the whole firmware (bootloader + app)

The bootloader cannot rewrite itself — a chip cannot erase the pages it is
executing from. So updating the **entire** firmware over CAN is done in two
phases, each with a writer that never touches its own region:

| Phase | Writer | Writes | Entered by | Host header |
|-------|--------|--------|-----------|-------------|
| **A** | bootloader | app region `0x08004000` | reboot into bootloader (CONFIG `0xB0`) | `OTA,<node>,<size>,<crc>` |
| **B** | running app | boot region `0x08000000` | app bootloader-receive mode (CONFIG `0xB2`) | `OTABL,<node>,<size>,<crc>` |

Phase B (`bootloader_update.c`) reuses the exact same `ota_protocol.c` state
machine and the same `0x7DD`/`0x7DE` CAN ids — only the flash backend differs
(it targets the 16 KB boot region, capacity-checked at START). The running app
already knows its enumerated node id, so per-node START targeting works without
the `BKP_DR2` hand-off the bootloader needs. After a CRC-verified image whose
reset vector looks sane, the app `SYSRESETREQ`s into the new bootloader.

Drive both phases from one command:

```bash
# Builds combined_firmware.bin too (single archival image); the over-CAN update
# consumes the two .bin halves:
./motor_control_apm32/tools/flash_bootloader_and_app.command   # (over SWD, first install)

# Combined field update over CAN — app first (safe), then bootloader:
motor_control_apm32/tools/ota_flash.py --port /dev/cu.usbserial-XXXX --node 2 \
    --app        motor_control_apm32/app/build-gcc/motor_control_apm32.bin \
    --bootloader motor_control_apm32/bootloader/build-gcc/dc_motor_bootloader.bin
```

The tool always flashes the **app first**: after phase A the node has a new app
plus the still-valid old bootloader (a safe state), so a botched phase B is
retriable while the app keeps running.

> ### ⚠️ Brick risk — phase B only
> From the moment phase B's START **erases** the boot region until the new image
> is verified and committed, the node has **no valid bootloader**. A power loss
> in that ~seconds window leaves the reset vector erased → HardFault on next
> reset → **SWD recovery only**. Mitigations built in: the app is the writer (so
> a *failed transfer* leaves the node running the app and the master can simply
> retry — only physical power loss bricks it), the new boot vector is
> sanity-checked before the reset, and an oversize image is rejected at START.
> **Operationally: keep power stable during phase B, send only a known-good
> bootloader `.bin`, and do not power-cycle a node whose phase B was interrupted
> until it has been re-flashed.**

A blank chip (no bootloader at all) cannot be reached over CAN — nothing is
running to receive frames. The first install must be SWD
(`flash_bootloader_and_app.command`).

## Recovery

- A node with an invalid/half-written app **stays in the bootloader** and keeps
  answering PING, so re-running `ota_flash.py` recovers it — no SWD needed.
- A **failed phase-B (bootloader) transfer** that did not lose power leaves the
  node running its app, so re-running the `--bootloader` step recovers it over
  CAN. Only a power loss *during* the boot-region write needs SWD.
- If the bootloader is lost (corrupted, or power lost mid-phase-B), reinstall
  over SWD with `motor_control_apm32/tools/flash_bootloader_and_app.command`.
- The 1 KB calibration page is never erased by an update, so calibration
  survives.

## Building a standalone (no-bootloader) image

For bench work without the bootloader, configure the app with
`-DWITH_BOOTLOADER=OFF`: it links at `0x08000000`, skips the `VTOR` relocation
and the reboot command, and is flashed directly by `probe_and_flash.command`.
