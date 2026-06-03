#ifndef BOOTLOADER_UPDATE_H
#define BOOTLOADER_UPDATE_H

/* Field-update the CAN bootloader itself (the 16 KB region at 0x08000000) over
 * CAN, driven from the running application.
 *
 * The bootloader cannot rewrite itself (a chip cannot erase the pages it is
 * executing from), so the application — which runs from 0x08004000 and never
 * touches the boot pages — is the only safe writer for that region. Together
 * with the bootloader's existing ability to write the application region, this
 * makes the whole firmware field-updatable over CAN:
 *
 *   phase A: master reboots node into bootloader -> bootloader writes the app
 *   phase B: master sends CONFIG 0xB2            -> app writes the bootloader
 *
 * BootloaderUpdateReceive() implements phase B. It is invoked from the CONFIG
 * ext-cmd CAN_CONFIG_CMD_UPDATE_BOOTLOADER (0xB2) and reuses the shared OTA
 * receive state machine (common/ota_protocol.c) over CAN ids 0x7DD/0x7DE, with
 * a flash backend pointed at the boot region. On a CRC-verified image whose
 * reset vector looks sane it resets the MCU so the new bootloader takes effect;
 * on timeout or a rejected image it returns so the application can resume and
 * the master can retry.
 *
 * Blocking: the caller must stop the motor first.
 *
 * DANGER — brick risk: from the moment the transfer erases the boot region
 * until a verified image is committed, the node has no valid bootloader; a
 * power loss in that window bricks it (SWD recovery only). Keep power stable,
 * send only a known-good bootloader image, and do not power-cycle a node whose
 * boot update was interrupted until it has been re-flashed. */
void BootloaderUpdateReceive(void);

#endif /* BOOTLOADER_UPDATE_H */
