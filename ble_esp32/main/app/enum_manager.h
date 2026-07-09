#pragma once

#include <stdint.h>

/*
 * Master-driven node-id enumeration manager (ESP32 master side).
 *
 * Drives the assignment protocol over CAN: a periodic cycle broadcasts
 * ENUM_POLL (roll-call) + ENUM_OFFER (lowest free id), collects ENUM_ACK(id,uid)
 * answers from the slaves for a short window, then folds them in via the pure
 * enum_logic — resolving duplicate claims with ENUM_ASSIGN and freeing the slots
 * of boards that have gone missing. Converges quickly while < 6 boards are
 * present, then settles to a ~1 Hz heartbeat once all 6 are assigned.
 *
 * Wiring: enum_manager_init() once at startup; enum_manager_tick() every control
 * loop; enum_manager_on_ack() from the CAN RX path for each ENUM_ACK frame.
 * Must not run during an OTA transfer (the caller already pauses the loop then).
 */

/** Reset assignment state and arm the first cycle. */
void enum_manager_init(void);

/** Advance the enumeration state machine. @param now_ms monotonic ms clock. */
void enum_manager_tick(uint32_t now_ms);

/** Feed one ENUM_ACK observation from the CAN RX path.
 *  @param wait_tick  slave boot age (ms) latched at this cycle's POLL
 *                    broadcast; larger = powered earlier; 0 = no time info
 *                    (legacy ACK or the slave has not heard a POLL yet). */
void enum_manager_on_ack(uint8_t id, uint32_t uid, uint32_t wait_tick);

/** Number of ids currently assigned to a present board (0..6). */
uint8_t enum_manager_assigned_count(void);

/** Bitmask of currently assigned ids: bit (id-1) set for each present board.
 *  0 when no board has enumerated yet. */
uint8_t enum_manager_present_mask(void);

/** Write a one-line enumeration summary into buf. Shows holder id/uid/tick
 *  pairs and the latest observed ACK id/uid/tick triples for diagnostics. */
void enum_manager_status(char *buf, int buflen);
