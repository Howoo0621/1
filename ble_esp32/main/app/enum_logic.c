#include "enum_logic.h"

#include <string.h>

void enum_logic_init(enum_state_t *st)
{
    memset(st, 0, sizeof(*st));
}

uint8_t enum_logic_assigned_count(const enum_state_t *st)
{
    uint8_t n = 0;
    for (int id = 1; id <= ENUM_MAX_NODES; id++) {
        if (st->holder_uid[id] != 0) {
            n++;
        }
    }
    return n;
}

/* True if `uid` appears in any observation this cycle. */
static int uid_observed(const enum_obs_t *obs, int n_obs, uint32_t uid)
{
    for (int i = 0; i < n_obs; i++) {
        if (obs[i].uid == uid) {
            return 1;
        }
    }
    return 0;
}

/* Lowest free id (holder == 0) in 1..ENUM_MAX_NODES, or 0 if none free. */
static uint8_t lowest_free(const uint32_t *holder)
{
    for (int id = 1; id <= ENUM_MAX_NODES; id++) {
        if (holder[id] == 0) {
            return (uint8_t)id;
        }
    }
    return 0;
}

void enum_logic_process(enum_state_t *st,
                        const enum_obs_t *obs, int n_obs,
                        uint8_t miss_threshold, uint32_t rnd,
                        enum_plan_t *plan)
{
    /* Gather the distinct UIDs that claimed each id this cycle. */
    uint32_t claimers[ENUM_MAX_NODES + 1][ENUM_MAX_NODES];
    int      n_claim[ENUM_MAX_NODES + 1];
    memset(n_claim, 0, sizeof(n_claim));

    for (int i = 0; i < n_obs; i++) {
        uint8_t id = obs[i].id;
        if (id < 1 || id > ENUM_MAX_NODES) {
            continue;
        }
        /* de-dup repeated acks from the same board within a cycle */
        int dup = 0;
        for (int k = 0; k < n_claim[id]; k++) {
            if (claimers[id][k] == obs[i].uid) { dup = 1; break; }
        }
        if (!dup && n_claim[id] < ENUM_MAX_NODES) {
            claimers[id][n_claim[id]++] = obs[i].uid;
        }
    }

    uint32_t new_holder[ENUM_MAX_NODES + 1];
    uint8_t  new_miss[ENUM_MAX_NODES + 1];
    memset(new_holder, 0, sizeof(new_holder));
    memset(new_miss, 0, sizeof(new_miss));

    uint32_t relocate[ENUM_MAX_NODES];
    int      n_reloc = 0;

    for (int id = 1; id <= ENUM_MAX_NODES; id++) {
        if (n_claim[id] >= 1) {
            /* One or more boards claim this id. Keep one (random on collision);
             * the rest must be relocated to free ids. */
            int keep = (n_claim[id] == 1) ? 0 : (int)(rnd % (uint32_t)n_claim[id]);
            new_holder[id] = claimers[id][keep];
            new_miss[id]   = 0;
            for (int k = 0; k < n_claim[id]; k++) {
                if (k != keep) {
                    relocate[n_reloc++] = claimers[id][k];
                }
            }
        } else {
            /* No ack for this id this cycle. Carry over the previous holder for
             * a few cycles (tolerate a dropped roll-call), unless that board is
             * actually present on another id this cycle. */
            uint32_t old = st->holder_uid[id];
            if (old != 0 && !uid_observed(obs, n_obs, old) &&
                (uint8_t)(st->miss[id] + 1) < miss_threshold) {
                new_holder[id] = old;
                new_miss[id]   = (uint8_t)(st->miss[id] + 1);
            }
            /* else: leave id free (board gone, or never held). */
        }
    }

    /* Place each relocated board into the lowest free id, emitting an ASSIGN. */
    plan->num_assigns = 0;
    for (int r = 0; r < n_reloc; r++) {
        uint8_t free_id = lowest_free(new_holder);
        if (free_id == 0) {
            break; /* no room (should not happen with <= ENUM_MAX_NODES boards) */
        }
        new_holder[free_id] = relocate[r];
        new_miss[free_id]   = 0;
        plan->assigns[plan->num_assigns].id  = free_id;
        plan->assigns[plan->num_assigns].uid = relocate[r];
        plan->num_assigns++;
    }

    memcpy(st->holder_uid, new_holder, sizeof(new_holder));
    memcpy(st->miss, new_miss, sizeof(new_miss));

    plan->offer_id = lowest_free(st->holder_uid);
}

/**
 * Time-based assignment using slave boot-time wait_tick.
 *
 * Flow:
 *   1. De-duplicate by UID, keep the earliest ACK per UID.
 *   2. Sort by wait_tick DESCENDING (larger tick = powered earlier = lower id).
 *   3. Validate existing slots: keep nodes whose claimed id matches.
 *   4. Assign free ids to new nodes in time-sorted order.
 *   5. Free nodes that disappear for miss_threshold cycles.
 */
void enum_logic_process_by_time(enum_state_t *st,
                                const enum_obs_t *obs, int n_obs,
                                uint8_t miss_threshold,
                                enum_plan_t *plan)
{
    /* ---- Step 1: UID de-duplication, keep earliest ACK ---- */
    enum_obs_t unique[ENUM_MAX_NODES];
    int n_unique = 0;
    for (int i = 0; i < n_obs; i++) {
        int found = -1;
        for (int k = 0; k < n_unique; k++) {
            if (unique[k].uid == obs[i].uid) { found = k; break; }
        }
        if (found >= 0) {
            if (obs[i].arrival_ms < unique[found].arrival_ms)
                unique[found] = obs[i];
        } else if (n_unique < ENUM_MAX_NODES) {
            unique[n_unique++] = obs[i];
        }
    }

    /* ---- Step 2: Sort by wait_tick DESCENDING ----
     * Larger tick = CAN ready earlier = powered earlier = lower id.
     * If both wait_ticks are 0 (legacy slaves), fall back to arrival_ms ASC. */
    for (int i = 1; i < n_unique; i++) {
        enum_obs_t key = unique[i];
        int j = i - 1;
        while (j >= 0) {
            bool swap = false;
            if (key.wait_tick != 0 && unique[j].wait_tick != 0) {
                /* Both have valid ticks: larger tick first. */
                swap = (unique[j].wait_tick < key.wait_tick);
            } else if (key.wait_tick == 0 && unique[j].wait_tick == 0) {
                /* Neither has tick: fall back to arrival_ms ascending. */
                swap = (unique[j].arrival_ms > key.arrival_ms);
            } else {
                /* One has tick, one doesn't: tick takes priority. */
                swap = (unique[j].wait_tick == 0 && key.wait_tick != 0);
            }
            if (!swap) break;
            unique[j + 1] = unique[j]; j--;
        }
        unique[j + 1] = key;
    }

    /* ---- Step 3: Validate existing slots ---- */
    plan->num_assigns = 0;

    for (int id = 1; id <= ENUM_MAX_NODES; id++) {
        uint32_t holder = st->holder_uid[id];
        if (holder == 0) continue;

        bool found = false;
        bool id_ok = false;
        for (int i = 0; i < n_unique; i++) {
            if (unique[i].uid == holder) {
                found = true;
                if (unique[i].id == (uint8_t)id) id_ok = true;
                break;
            }
        }

        if (!found) {
            st->miss[id]++;
            if (st->miss[id] >= miss_threshold) {
                st->holder_uid[id] = 0;
                st->miss[id] = 0;
            }
        } else if (id_ok) {
            st->miss[id] = 0;
        } else {
            /* Node在线但 id 不匹配：释放旧槽位 */
            st->holder_uid[id] = 0;
            st->miss[id] = 0;
        }
    }

    /* ---- Step 4: Assign free ids to new nodes in time-sorted order ---- */
    for (int i = 0; i < n_unique; i++) {
        bool already_held = false;
        for (int id = 1; id <= ENUM_MAX_NODES; id++) {
            if (st->holder_uid[id] == unique[i].uid) {
                already_held = true;
                break;
            }
        }
        if (already_held) continue;

        uint8_t free_id = lowest_free(st->holder_uid);
        if (free_id == 0) break;

        st->holder_uid[free_id] = unique[i].uid;
        st->miss[free_id] = 0;
        if (plan->num_assigns < ENUM_MAX_NODES) {
            plan->assigns[plan->num_assigns].id  = free_id;
            plan->assigns[plan->num_assigns].uid = unique[i].uid;
            plan->num_assigns++;
        }
    }

    /* ---- Step 5: offer_id = lowest free slot ---- */
    plan->offer_id = lowest_free(st->holder_uid);
}