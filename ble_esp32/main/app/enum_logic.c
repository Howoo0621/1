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
