# Flashing all boards over CAN (operator guide)

This is the step-by-step procedure an operator follows to update the firmware on
**every APM32 motor-control board on the CAN bus**, driven entirely from the
ESP32-C3 BLE master's USB-serial port — no SWD probe, no opening the enclosure.

If you want the *architecture* (memory layout, boot decision, wire protocol),
read [`FIRMWARE_OVER_CAN.md`](FIRMWARE_OVER_CAN.md) first. This document is the
hands-on runbook.

> **Prerequisite — the bootloader must already be installed on each board.**
> Firmware-over-CAN only works once the 16 KB CAN bootloader is on the board (a
> one-time SWD install, see [§5](#5-first-time-bootloader-install-over-swd)). A
> board shipped without it cannot be flashed over CAN.

> **Status:** the protocol is covered by host unit tests (`tests/host/motor`,
> 16/16) and both sides build and fit, but the end-to-end CAN transfer has **not
> yet been hardware-validated**. Validate one board before flashing a whole rack.

---

## 1. What you need

| Item | Detail |
|------|--------|
| ESP32-C3 master | Powered, on the same CAN bus as the slaves, reachable over USB serial |
| Master UART port | e.g. `/dev/cu.usbserial-XXXX` (macOS) or `/dev/ttyUSB0` (Linux); 115200 baud |
| Application image | The APM32 app `.bin`, **built with `WITH_BOOTLOADER=ON`** (linked at `0x08004000`) |
| Host tool | `motor_control_apm32/tools/ota_flash.py` (needs `pyserial`) |
| Python env | `conda activate apm32-dev` (provides `pyserial`) |

The host tool talks to the master over UART; the master reboots each target slave
into its bootloader and relays the image to it over CAN. **Bus wiring, master, and
slaves stay powered for the whole session** — do not unplug a board mid-update.

### Build the image

```bash
# WITH_BOOTLOADER=ON is the default for this build dir.
cmake --build motor_control_apm32/app/build-gcc
# Result: motor_control_apm32/app/build-gcc/motor_control_apm32.bin
```

> **Do not** send the bootloader image or a standalone (`WITH_BOOTLOADER=OFF`,
> `0x08000000`) image over CAN. Those overwrite the wrong region. The flasher
> only accepts the application `.bin` linked at `0x08004000`.

### Find the master's serial port

```bash
# macOS
ls /dev/cu.usbserial-* /dev/cu.wchusbserial* 2>/dev/null
# Linux
ls /dev/ttyUSB* /dev/ttyACM* 2>/dev/null
```

Use that path as `--port` below.

---

## 2. Know your node IDs

Each slave has a CAN **node id** in the range **`1 … MOTOR_TOTAL_COUNT` (6)**.
The flasher targets one node at a time with `--node`.

- IDs are assigned by the **daisy-chain enumeration**, which re-runs on **every
  power-on** (each board claims `max-heard + 1`; the id is not stored in flash),
  so on a healthy bus the live nodes are a contiguous run `1, 2, 3, …` that
  always matches the physical chain order — moving or hot-plugging a board
  re-enumerates it. See the enumeration notes in `app_config.h` (`0x7E0/0x7E1`).
  During an OTA the running app hands its enumerated id to the bootloader in a
  backup register, so `--node` targeting still works.
- **Duplicate ids are resolved automatically.** If the PMOS power cascade is
  defeated (e.g. the whole rack is switched on at once) several boards can
  probe together and tentatively claim the same id. A second **claim-and-defend**
  phase fixes this: each board broadcasts a CLAIM (`0x7E2`) carrying its chip
  UID; on a same-id clash the lower UID keeps the id and the others bump up,
  converging to a unique `1…N` before anyone finalizes. A board already running
  (finalized) always wins, so a late/hot-plugged peer never steals a live id.
  You no longer need to stagger power-up to get clean ids — but see the
  deploy caveat below for getting the *fixed* firmware onto boards that are
  still running the old (collision-prone) build.
- There is **no "list nodes" command** on the master. To learn how many boards
  are present, trigger a calibration or a query and count the distinct `id`
  fields the master reports, or simply know your rack size (typically 6).

If you target a node id that is not on the bus, the master times out waiting for
the bootloader and reports
`{"ota":"error","msg":"target did not enter bootloader"}` — harmless, just move on.

> **Deploy caveat (one-time).** The collision fix lives in the *application*, so
> a rack still running the **old** firmware can still come up with duplicate ids
> after a bulk power-on — and you can't reliably OTA a node whose id is shared.
> To roll the fix out: power the rack so the cascade staggers (or power boards
> up one at a time) to get clean `1…N`, then OTA the new app to each node. Once
> every board runs the new firmware, bulk power-on is safe. A board that comes
> up with a duplicate id (old firmware) can also just be power-cycled with
> proper staggering before flashing.

---

## 3. Flash one board (always do this first)

Validate the whole chain on a single board before looping over the rack.

```bash
conda activate apm32-dev

motor_control_apm32/tools/ota_flash.py \
    --port /dev/cu.usbserial-XXXX \
    --node 1 \
    motor_control_apm32/app/build-gcc/motor_control_apm32.bin
```

What you should see:

```
image  : .../motor_control_apm32.bin
size   : 21760 bytes
crc32  : 0x1a2b3c4d
node   : 1
-> OTA,1,21760,1a2b3c4d
  xmodem: 21760/21760 bytes (100%)
waiting for master result...
  master: {"motor":"DC", "ota":"start", "id":1, "size":21760}
  master: {"motor":"DC", "ota":"done", "id":1}
```

The line that confirms success is **`"ota":"done"`** for that `id`. The board then
reboots into the new application. Power-cycle is **not** required — the bootloader
jumps to the app via the `GO` command.

> **Read the master output, not just the exit code.** `ota_flash.py` exits
> non-zero only when the *UART/XMODEM* transfer fails. If the node rejects the
> image (bad CRC/size) the master prints `{"ota":"error",...}` but the tool may
> still exit 0. Always confirm you saw a matching `"ota":"done"`.

---

## 4. Flash every board

Once a single board is verified, loop over all node ids. The master handles each
update **synchronously**, so flash them one after another — never concurrently
(only one node updates at a time; a START is addressed to a specific node).

### 4a. Bash loop (copy-paste)

```bash
conda activate apm32-dev

PORT=/dev/cu.usbserial-XXXX
IMAGE=motor_control_apm32/app/build-gcc/motor_control_apm32.bin
NODES="1 2 3 4 5 6"          # adjust to the ids actually on your bus

for n in $NODES; do
  echo "==================== node $n ===================="
  motor_control_apm32/tools/ota_flash.py --port "$PORT" --node "$n" "$IMAGE"
  echo
done
```

After the loop, **scroll back through the output and confirm one
`"ota":"done"` per node.** A node that printed `"ota":"error"` (or never reached
`done`) was *not* updated — re-flash just that node (it stays in the bootloader
and keeps answering, so a retry recovers it; see [§6](#6-recovery)).

### 4b. Why there's no single "flash all" command

The transfer is point-to-point and stop-and-wait, and the bootloader can only
service one session at a time. Flashing the bus is therefore an ordered sequence
of single-node updates — exactly the loop above. If you flash often, wrap the
loop in your own script; keep the per-node result check.

### 4c. Order and timing

- Order doesn't matter functionally; ascending id is convenient for tracking.
- Each board is offline only during its own update (a few seconds for ~20 KB),
  then immediately runs the new app. The rest of the bus keeps running.
- Total time ≈ `N × (reboot-to-bootloader ~1 s + transfer)`.

---

## 5. First-time bootloader install (over SWD)

A board with no bootloader must be initialized once with an SWD probe. This
flashes the bootloader **and** the application together:

```bash
cmake --build motor_control_apm32/app/build-gcc
./motor_control_apm32/tools/flash_bootloader_and_app.command
```

After this one-time step the board accepts all future updates over CAN. Do this
for each new board before it joins the bus. (See HIL/flash setup notes for the
NRST-not-wired workaround baked into `probe_and_flash.command`.)

The script also writes a single `combined_firmware.bin` (bootloader padded to
16 KB + app) for archival.

---

## 5b. Updating the bootloader too (entire firmware over CAN)

Normally only the application is updated over CAN; the bootloader is installed
once over SWD (§5). But the **bootloader can also be updated over CAN** — the
running app writes its own boot region. Pass both halves to flash the whole
firmware in one go (app first, then bootloader):

```bash
motor_control_apm32/tools/ota_flash.py --port "$PORT" --node "$n" \
    --app        motor_control_apm32/app/build-gcc/motor_control_apm32.bin \
    --bootloader motor_control_apm32/bootloader/build-gcc/dc_motor_bootloader.bin
```

> **⚠️ Brick risk (bootloader phase only).** While the boot region is being
> written the node has no valid bootloader; a **power loss** in that window
> bricks it (SWD recovery only). Keep power stable, and don't power-cycle a node
> whose bootloader phase was interrupted until it's re-flashed. A *failed
> transfer* (no power loss) is safe — the app keeps running, just retry.
> Full design + the new `OTABL`/`0xB2` path: [`FIRMWARE_OVER_CAN.md`](FIRMWARE_OVER_CAN.md#updating-the-whole-firmware-bootloader--app).
> **Note:** phase B is not yet hardware-validated — test on a sacrificial board first.

---

## 6. Recovery

The design fails safe — a botched update never bricks a board:

- A node with a **half-written or invalid app stays in the bootloader** and keeps
  answering `PING`. Re-run `ota_flash.py` for that node; no SWD needed.
- The **1 KB calibration page** (`0x0801FC00`) is never erased by an update, so
  MT6701 calibration survives a re-flash. (The node id is not stored in flash —
  it re-enumerates on the next power-on.)
- If a node won't enter the bootloader on its own, the master can force it: a
  CONFIG CAN frame with `ext_cmd = 0xB0` (`CAN_CONFIG_CMD_REBOOT_BOOTLOADER`).
  `ota_flash.py` already does this as its first step.
- If **both** the bootloader and app are lost (e.g. bootloader corrupted, or the
  board never had a bootloader), reinstall over SWD with
  `flash_bootloader_and_app.command` ([§5](#5-first-time-bootloader-install-over-swd)).

---

## 7. Troubleshooting

| Symptom (master JSON / tool output) | Cause | Fix |
|-------------------------------------|-------|-----|
| `master never sent 'C' (XMODEM start)` | Master didn't enter XMODEM — wrong port, master busy, or target never reached bootloader | Check `--port`; confirm the master is the C3 gateway at 115200; retry |
| `{"ota":"error","msg":"target did not enter bootloader"}` | Node id not on the bus, or that node is unpowered / off the CAN bus | Verify the id is live; check bus wiring/termination/power |
| `{"ota":"error","msg":"image CRC/size rejected by node"}` | Wrong image (not the `0x08004000` app build), or image larger than the 111 KB app region | Rebuild with `WITH_BOOTLOADER=ON`; send `.../build-gcc/motor_control_apm32.bin` only |
| `{"ota":"error","msg":"xmodem/transfer failed"}` | UART glitches / dropped blocks | Retry; use a better cable; reduce serial contention |
| `block N not ACKed after 10 tries` | UART link to the master is unstable | Reseat the USB cable; close other serial monitors holding the port |
| No `"ota":"done"` but no error either | Node rejected late, or master output was truncated | Re-flash that node and watch the full output |
| `pyserial not found` | Wrong Python env | `conda activate apm32-dev` (or `pip install pyserial`) |

**Golden rule:** a board is only updated if you saw `"ota":"done"` for its id.
Everything else means re-flash that node.

---

## 8. Quick reference

```bash
# 0. one-time per board (SWD): install bootloader + app
./motor_control_apm32/tools/flash_bootloader_and_app.command

# 1. build the OTA-able app image
cmake --build motor_control_apm32/app/build-gcc

# 2. flash one node over CAN via the master
motor_control_apm32/tools/ota_flash.py --port /dev/cu.usbserial-XXXX \
    --node 1 motor_control_apm32/app/build-gcc/motor_control_apm32.bin

# 3. flash the whole bus (confirm one "ota":"done" per node afterwards)
for n in 1 2 3 4 5 6; do
  motor_control_apm32/tools/ota_flash.py --port /dev/cu.usbserial-XXXX \
      --node "$n" motor_control_apm32/app/build-gcc/motor_control_apm32.bin
done
```

| Thing | Value |
|-------|-------|
| Host trigger line | `OTA,<node>,<size>,<crc32hex>` then XMODEM-1K of the `.bin` |
| Node ids | `1 … 6` (`MOTOR_TOTAL_COUNT`) |
| App load address | `0x08004000` (build with `WITH_BOOTLOADER=ON`) |
| OTA CAN ids | req `0x7DD`, resp `0x7DE` |
| Reboot-to-bootloader | CONFIG frame `ext_cmd = 0xB0` |
| Success signal | `{"ota":"done","id":<n>}` |
| Master baud | 115200 |
