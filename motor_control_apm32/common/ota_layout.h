/*
 * ota_layout.h — flash map shared by the bootloader, the application, and
 * the host tooling. Single source of truth for the bootloader/app split.
 *
 * APM32F103CB, 128 KB flash:
 *   0x08000000  bootloader   16 KB
 *   0x08004000  active app    54 KB
 *   0x08011800  staging app   54 KB
 *   0x0801F000  OTA metadata   3 KB
 *   0x0801FC00  calibration    1 KB
 *
 * The node id is no longer stored in flash: it is re-enumerated on every
 * power-on from the daisy-chain probe (see app/Source/node_id.c) and handed to
 * the bootloader across the reboot in a backup register, so the 1 KB page that
 * used to sit at 0x0801F800 is now part of the application window.
 */
#ifndef OTA_LAYOUT_H
#define OTA_LAYOUT_H

#define OTA_FLASH_BASE    0x08000000UL
#define OTA_BOOT_SIZE     0x00004000UL                       /* 16 KB        */
#define OTA_APP_BASE      0x08004000UL
#define OTA_SLOT_SIZE     0x0000D800UL                       /* 54 KB        */
#define OTA_APP_END       (OTA_APP_BASE + OTA_SLOT_SIZE)
#define OTA_STAGING_BASE  OTA_APP_END
#define OTA_STAGING_END   (OTA_STAGING_BASE + OTA_SLOT_SIZE)
#define OTA_META_BASE     OTA_STAGING_END
#define OTA_META_SIZE     0x00000C00UL                       /* 3 KB         */
#define OTA_CALIB_BASE    0x0801FC00UL                       /* last 1 KB    */
#define OTA_FLASH_PAGE    0x00000400UL                       /* 1 KB pages   */
#define OTA_APP_CAPACITY  OTA_SLOT_SIZE

#if (OTA_META_BASE + OTA_META_SIZE) != OTA_CALIB_BASE
#error "OTA flash layout must end immediately before calibration"
#endif

/* BKP_DR1 magic the application writes to request "stay in the bootloader".
 * Backup registers survive a SYSRESETREQ soft reset (not the backup domain). */
#define OTA_BKP_MAGIC     0xB007u

#endif /* OTA_LAYOUT_H */
