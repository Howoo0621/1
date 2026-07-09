#pragma once

#include <stdint.h>

/*
 * Pure node-id assignment logic for the master-driven enumeration, host
 * unit-tested. The driver (enum_manager.c) handles CAN/timing and calls this
 * once per cycle with the ENUM_ACK observations it collected.
 *
 * Model: the master owns which id (1..ENUM_MAX_NODES) is held by which slave
 * UID. Each cycle it roll-calls (ENUM_POLL) and offers the lowest free id
 * (ENUM_OFFER); slaves answer ENUM_ACK(id, uid, boot age). The slave latches
 * its boot age at every POLL it hears; the driver converts each report to an
 * absolute boot-instant estimate in the master clock (boot_est = the cycle's
 * POLL send time - reported age, mod 2^24 ms). Because POLL is a broadcast,
 * every board latches at the same instant, so boot_est is anchored the same
 * way for every board and stays comparable across cycles — a board that boots
 * late or loses one POLL is simply carried (or re-observed next cycle) with a
 * consistent value instead of an age inflated by whole poll periods. The
 * legacy enum_logic_process() folds duplicate claims by id. The current
 * enum_logic_process_by_time() orders ids by boot_est (earliest boot = id 1):
 *   - same id claimed by >1 uid  -> keep one (random), relocate the others to
 *                                   free ids via ENUM_ASSIGN
 *   - a held id not heard for >= miss_threshold cycles -> freed (board gone)
 *   - by-time mode may renumber any observed or carried board until the roster
 *     has converged, so late ACKs cannot lock in the wrong physical order
 */

#define ENUM_MAX_NODES 6

/** boot_est value meaning "no time information" (legacy 5-byte ACK, or the
 *  slave has not heard a POLL yet). Real estimates are 24-bit (mod 2^24 ms). */
#define ENUM_BOOT_EST_NONE 0xFFFFFFFFu

/** Assignment state owned by the master. holder_uid[id] is the UID holding id
 *  (0 = free); index 0 is unused so ids read naturally as 1..ENUM_MAX_NODES. */
typedef struct {
    uint32_t holder_uid[ENUM_MAX_NODES + 1];
    uint32_t holder_boot_est[ENUM_MAX_NODES + 1]; /* boot instant, master clock
                                                     ms mod 2^24; _NONE = unknown */
    uint8_t  miss[ENUM_MAX_NODES + 1];   /* consecutive cycles id went unheard */
    uint8_t  stable_cycles;              /* full-roster cycles with no assigns */
    uint8_t  roster_locked;              /* full roster has stayed stable */
} enum_state_t;

/** One ENUM_ACK observation collected during a cycle. */
typedef struct {
    uint8_t  id;
    uint32_t uid;
    uint32_t arrival_ms;
    uint32_t boot_est;      /* estimated boot instant (master clock, ms mod 2^24):
                               cycle POLL send time - slave-reported boot age;
                               smaller = powered earlier. ENUM_BOOT_EST_NONE if
                               the slave gave no time info. */
} enum_obs_t;

/** One ENUM_ASSIGN action the master must broadcast (relocate uid -> id). */
typedef struct {
    uint8_t  id;
    uint32_t uid;
} enum_assign_t;

/** The plan produced for one cycle. */
typedef struct {
    enum_assign_t assigns[ENUM_MAX_NODES]; /* boards to relocate this cycle  */
    uint8_t       num_assigns;
    uint8_t       offer_id;                /* id to offer next (0 = all held) */
} enum_plan_t;

/** Reset to "nothing assigned". */
void enum_logic_init(enum_state_t *st);

/**
 * Fold one cycle's observations into the assignment state and produce the plan.
 *
 * @param st             assignment state (mutated in place)
 * @param obs            ENUM_ACK observations collected this cycle
 * @param n_obs          number of observations
 * @param miss_threshold cycles a held id may go unheard before it is freed
 * @param rnd            randomness for collision tiebreaks (e.g. esp_random())
 * @param plan           output: relocations to broadcast + the id to offer next
 */
void enum_logic_process(enum_state_t *st,
                        const enum_obs_t *obs, int n_obs,
                        uint8_t miss_threshold, uint32_t rnd,
                        enum_plan_t *plan);

/** Number of currently-held ids (0..ENUM_MAX_NODES). */
uint8_t enum_logic_assigned_count(const enum_state_t *st);

/**
 * Time-based assignment: deduplicate by UID, sort by boot_est ascending
 * (signed 24-bit circular compare, so the mod-2^24 wrap is handled), then
 * assign id=1..N. Before the full roster locks, existing assignments may
 * be corrected whenever a late ACK proves the physical order. Nodes that
 * disappear for miss_threshold cycles are freed. If boot_est is
 * ENUM_BOOT_EST_NONE (legacy slave / no POLL heard yet), arrival order is
 * used as a compatibility fallback and physical order is not guaranteed.
 */
void enum_logic_process_by_time(enum_state_t *st,
                                const enum_obs_t *obs, int n_obs,
                                uint8_t miss_threshold,
                                enum_plan_t *plan);
