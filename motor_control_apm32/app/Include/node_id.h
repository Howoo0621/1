#ifndef NODE_ID_H
#define NODE_ID_H

#include <stdint.h>

/* Runtime, flash-persisted daisy-chain node id.
 *
 * NodeIdInit() must be called once at boot, after BoardCanInit() (it uses the
 * CAN bus) and SystemTickInit() (it uses the millisecond clock). It loads a
 * previously assigned id from flash, or — on an un-provisioned board — probes
 * the bus for the highest id already claimed by upstream nodes and claims the
 * next one, then persists it. Because power cascades down the chain in
 * topological order, node 1 claims 1, node 2 sees 1 and claims 2, and so on.
 *
 * Steady-state CAN handling (can_service.c) answers enumeration probes with
 * NodeIdGet() so a downstream node can discover this node during its boot. */

void NodeIdInit(void);

/* The assigned id (NODE_ID_MIN..NODE_ID_MAX) once provisioned, or
 * NODE_ID_UNSET before NodeIdInit() completes. */
uint8_t NodeIdGet(void);

/* Clears the persisted id and resets the MCU so it re-enumerates. Does not
 * return. Used by the CAN_CONFIG_CMD_RESET_NODE_ID command. */
void NodeIdResetAndReboot(void);

#endif /* NODE_ID_H */
