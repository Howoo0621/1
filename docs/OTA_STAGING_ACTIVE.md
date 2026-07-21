# APM32 Phase A Staging + Active OTA

## Flash layout

| Region | Address | Size |
| --- | --- | ---: |
| Bootloader | `0x08000000..0x08003FFF` | 16 KB |
| Active application | `0x08004000..0x080117FF` | 54 KB |
| Staging application | `0x08011800..0x0801EFFF` | 54 KB |
| OTA metadata | `0x0801F000..0x0801FBFF` | 3 KB |
| Calibration | `0x0801FC00..0x0801FFFF` | 1 KB |

Application images are linked for `0x08004000` and must not exceed 54 KB.

## Commit rules

1. START erases Staging only. Active and calibration are untouched.
2. DATA is written to Staging with sequence and duplicate-frame checks.
3. END verifies the received CRC, reads Staging back, checks its CRC again,
   and validates the stack pointer and reset vector.
4. A valid image creates a CRC-protected pending record. Its magic word is
   programmed last so an interrupted metadata write cannot become valid.
5. GO copies Staging to Active, verifies Active, clears the pending record,
   and jumps to Active.
6. If power fails while copying, the pending record and complete Staging image
   remain. The next boot erases Active and repeats the copy.
7. If END rejects the image, the bootloader returns to the unchanged Active
   application. A later transfer must begin with a new START.

Phase B bootloader updates are unchanged. They still have a power-loss brick
window and require stable power and an attached SWD probe.

## Acceptance tests

Every run must retain the CAN capture, ESP32 UART log, APM32 UART log, image
SHA-256, node UID, duration, retry count, and final Flash dumps.

### Phase A unicast and broadcast

- Update every node individually, then update all enumerated nodes with node
  `255`.
- Confirm the target version and UID on every node.
- Dump calibration before and after and require byte-for-byte equality plus a
  valid calibration CRC.

### Transfer beyond XMODEM block 8

- Transfer an image larger than 16 KB at least ten times.
- Require progress beyond block 8, no three-second host ACK timeout, and a
  successful END/DONE/GO sequence on every run.

### Bad image CRC

- Run `ota_flash.py` with `--corrupt-end-crc`.
- Require `OTA_ERR_CRC`, automatic return to the old application, unchanged
  Active dump, and unchanged version.
- Retry the clean image and require a new START followed by success.

### Lost DATA and lost ACK

- Arm `OTAINJECT,drop_data,5`, then perform an OTA. Require retransmission and
  a successful image.
- Arm `OTAINJECT,drop_ack,5`, then perform an OTA. Require the duplicate DATA
  to be re-ACKed without a duplicate Flash write.

### Power loss

- Cut target power at 5%, 50%, and 95% of Staging reception. On power-up the
  old version must run; a clean retry must succeed.
- Cut power while Active is being copied at its first, middle, and last page.
  On power-up the bootloader must report a pending staged image, repeat the
  copy, verify Active, and boot the new version. Repeat each point three times.

### No accumulation

Run at least five application OTAs with
`ble_esp32/tools/ota_app_overwrite_calib_check.py`. After every iteration:

- Active and Staging prefixes equal the input image.
- Both slot tails are erased `0xFF`.
- OTA metadata is fully erased after commit.
- Calibration is byte-identical to its baseline and its CRC remains valid.

### Phase B boundary

- On a sacrificial board with regulated power and SWD attached, run a combined
  app plus bootloader update and confirm app is updated first.
- Deliberately remove power during Phase B once. The expected result is a node
  recoverable only by SWD; document the recovery dump and procedure.
