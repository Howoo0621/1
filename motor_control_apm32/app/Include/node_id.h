#ifndef NODE_ID_H
#define NODE_ID_H

#include <stdint.h>
#include <stdbool.h>

/* Runtime node id, assigned by the ESP32 master (master-driven enumeration).
 *
 * The slave is passive: NodeIdInit() only initialises local state (id = UNSET,
 * read the chip UID). The id is then set when the master offers/assigns one over
 * CAN (see can_service.c, ENUM_OFFER / ENUM_ASSIGN). Until provisioned the node
 * has id NODE_ID_UNSET and ignores motor commands.
 *
 * The id is not stored in flash, so on every (re)boot — including an OTA
 * software reboot that bypasses the power-on cascade — the node comes up UNSET
 * and is re-assigned by the master. The chip UID lets the master tell boards
 * apart and target one specifically. */

void NodeIdInit(void);

/* The assigned id (NODE_ID_MIN..NODE_ID_MAX), or NODE_ID_UNSET if the master
 * has not yet provisioned this node. */
uint8_t NodeIdGet(void);

/* Set the node id (called when the master offers/assigns one). Out-of-range
 * values other than NODE_ID_UNSET are ignored. */
void NodeIdSet(uint8_t id);

/* This node's 32-bit chip UID, reported in ENUM_ACK so the master can
 * distinguish boards. Read from the MCU unique-device-id registers, folded to
 * 32 bits. Stable per physical board. */
uint32_t NodeIdGetUid(void);

#endif /* NODE_ID_H */
