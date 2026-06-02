#ifndef NODE_ID_STORAGE_H
#define NODE_ID_STORAGE_H

#include <stdint.h>

/* Persistent storage for the daisy-chain node id. The id lives in its own
 * 1 KB flash page (OTA_NODEID_BASE), above the application window so it
 * survives firmware-over-CAN updates. Load is a pure read (no FMC), so the
 * bootloader can use it too; Save/Clear program/erase the page. */

/* Writes *id and returns 1 if a valid persisted node id is present. */
uint8_t NodeIdStorageLoad(uint8_t *id);

/* Persists id to the node-id flash page. Returns 1 on success. */
uint8_t NodeIdStorageSave(uint8_t id);

/* Erases the node-id page so the next boot re-enumerates. Returns 1 on success. */
uint8_t NodeIdStorageClear(void);

#endif /* NODE_ID_STORAGE_H */
