#pragma once

#include <stdint.h>

/*
 * Pure node-id assignment logic for the master-driven enumeration, host
 * unit-tested. The driver (enum_manager.c) handles CAN/timing and calls this
 * once per cycle with the ENUM_ACK observations it collected.
 *
 * Model: the master owns which id (1..ENUM_MAX_NODES) is held by which slave
 * UID. Each cycle it roll-calls (ENUM_POLL) and offers the lowest free id
 * (ENUM_OFFER); slaves answer ENUM_ACK(id, uid, wait_tick). The legacy
 * enum_logic_process() folds duplicate claims by id. The current
 * enum_logic_process_by_time() keeps a boot-time wait_tick per UID and binds
 * each physical UID to a stable id slot:
 *   - same id claimed by >1 uid  -> keep one (random), relocate the others to
 *                                   free ids via ENUM_ASSIGN
 *   - a known UID that comes back as id 0 or the wrong id -> assigned back to
 *     its existing slot
 *   - a held id not heard for >= miss_threshold cycles -> offline for
 *     present_mask purposes, but the UID slot stays reserved
 *   - wait_tick orders only first-time unknown UIDs into genuinely empty slots;
 *     once a UID is known, reboot timing never reshuffles ids
 */

#define ENUM_MAX_NODES 6

/** Assignment state owned by the master. holder_uid[id] is the UID holding id
 *  (0 = free); index 0 is unused so ids read naturally as 1..ENUM_MAX_NODES. */
typedef struct {
    uint32_t holder_uid[ENUM_MAX_NODES + 1];
    uint32_t holder_wait_tick[ENUM_MAX_NODES + 1];
    uint8_t  miss[ENUM_MAX_NODES + 1];   /* consecutive cycles slot went unheard */
    uint8_t  stable_cycles;              /* full-roster cycles with no assigns */
    uint8_t  roster_locked;              /* full roster has stayed stable */
} enum_state_t;

/** One ENUM_ACK observation collected during a cycle. */
typedef struct {
    uint8_t  id;
    uint32_t uid;
    uint32_t arrival_ms;
    uint32_t wait_tick;     /* slave boot-time wait (ms); larger = powered earlier */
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
 * @param miss_threshold cycles a held id may go unheard before legacy mode frees it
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
 * Time-based fixed-slot assignment: known UIDs keep their slot even after long
 * offline periods and are reassigned back if they report id 0/wrong id. Unknown
 * UIDs are sorted by wait_tick (descending) only while filling empty slots for
 * the first time. If wait_tick is 0 (legacy slave), arrival order is used as a
 * compatibility fallback and physical order is not guaranteed for first fill.
 */
void enum_logic_process_by_time(enum_state_t *st,
                                const enum_obs_t *obs, int n_obs,
                                uint8_t miss_threshold,
                                enum_plan_t *plan);
