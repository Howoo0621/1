#include "enum_logic.h"

#include <stdbool.h>
#include <string.h>

#define ENUM_TIME_STABLE_LOCK_CYCLES 3U

typedef struct {
    uint8_t  id;
    uint8_t  miss;
    uint8_t  observed;
    uint32_t uid;
    uint32_t boot_est;
    uint32_t arrival_ms;
} enum_known_t;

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
    uint32_t claimers[ENUM_MAX_NODES + 1][ENUM_MAX_NODES];
    int      n_claim[ENUM_MAX_NODES + 1];
    memset(n_claim, 0, sizeof(n_claim));

    for (int i = 0; i < n_obs; i++) {
        uint8_t id = obs[i].id;
        if (id < 1 || id > ENUM_MAX_NODES) {
            continue;
        }
        int dup = 0;
        for (int k = 0; k < n_claim[id]; k++) {
            if (claimers[id][k] == obs[i].uid) {
                dup = 1;
                break;
            }
        }
        if (!dup && n_claim[id] < ENUM_MAX_NODES) {
            claimers[id][n_claim[id]++] = obs[i].uid;
        }
    }

    uint32_t new_holder[ENUM_MAX_NODES + 1];
    uint32_t new_boot_est[ENUM_MAX_NODES + 1];
    uint8_t  new_miss[ENUM_MAX_NODES + 1];
    memset(new_holder, 0, sizeof(new_holder));
    memset(new_miss, 0, sizeof(new_miss));
    for (int id = 0; id <= ENUM_MAX_NODES; id++) {
        new_boot_est[id] = ENUM_BOOT_EST_NONE;
    }

    uint32_t relocate[ENUM_MAX_NODES];
    int      n_reloc = 0;

    for (int id = 1; id <= ENUM_MAX_NODES; id++) {
        if (n_claim[id] >= 1) {
            int keep = (n_claim[id] == 1) ? 0 : (int)(rnd % (uint32_t)n_claim[id]);
            new_holder[id] = claimers[id][keep];
            new_miss[id] = 0;
            for (int k = 0; k < n_claim[id]; k++) {
                /* Bound the write: across all ids the displaced claimers can
                 * exceed ENUM_MAX_NODES (up to ENUM_MAX_NODES per id), but only
                 * ENUM_MAX_NODES ids exist so no more than that can ever be
                 * reassigned below (lowest_free() runs out first). Capping here
                 * prevents a relocate[] stack overflow. */
                if (k != keep && n_reloc < ENUM_MAX_NODES) {
                    relocate[n_reloc++] = claimers[id][k];
                }
            }
        } else {
            uint32_t old = st->holder_uid[id];
            if (old != 0 && !uid_observed(obs, n_obs, old) &&
                (uint8_t)(st->miss[id] + 1) < miss_threshold) {
                new_holder[id] = old;
                new_boot_est[id] = st->holder_boot_est[id];
                new_miss[id] = (uint8_t)(st->miss[id] + 1);
            }
        }
    }

    plan->num_assigns = 0;
    for (int r = 0; r < n_reloc; r++) {
        uint8_t free_id = lowest_free(new_holder);
        if (free_id == 0) {
            break;
        }
        new_holder[free_id] = relocate[r];
        new_miss[free_id] = 0;
        plan->assigns[plan->num_assigns].id = free_id;
        plan->assigns[plan->num_assigns].uid = relocate[r];
        plan->num_assigns++;
    }

    memcpy(st->holder_uid, new_holder, sizeof(new_holder));
    memcpy(st->holder_boot_est, new_boot_est, sizeof(new_boot_est));
    memcpy(st->miss, new_miss, sizeof(new_miss));
    st->stable_cycles = 0;
    st->roster_locked = 0;

    plan->offer_id = lowest_free(st->holder_uid);
}

static int find_known_uid(const enum_known_t *known, int n_known, uint32_t uid)
{
    for (int i = 0; i < n_known; i++) {
        if (known[i].uid == uid) {
            return i;
        }
    }
    return -1;
}

/* Signed circular difference of two 24-bit boot instants: negative means `a`
 * is earlier than `b`. Valid while true boot times lie within +/-2^23 ms
 * (~2.3 h) of each other, which the power-on cascade guarantees. */
static int32_t boot_est_diff(uint32_t a, uint32_t b)
{
    return (int32_t)(((a - b + 0x800000u) & 0xFFFFFFu)) - 0x800000;
}

static bool known_should_swap(const enum_known_t *left, const enum_known_t *right)
{
    bool l_timed = (left->boot_est != ENUM_BOOT_EST_NONE);
    bool r_timed = (right->boot_est != ENUM_BOOT_EST_NONE);

    if (l_timed && r_timed) {
        int32_t d = boot_est_diff(left->boot_est, right->boot_est);
        if (d != 0) {
            return d > 0;   /* earlier boot first */
        }
    } else if (!l_timed && !r_timed) {
        if (left->arrival_ms != right->arrival_ms) {
            return left->arrival_ms > right->arrival_ms;
        }
    } else {
        return !l_timed && r_timed;   /* timed boards sort before untimed */
    }

    return left->uid > right->uid;
}

static void sort_known_by_time(enum_known_t *known, int n_known)
{
    for (int i = 1; i < n_known; i++) {
        enum_known_t key = known[i];
        int j = i - 1;
        while ((j >= 0) && known_should_swap(&known[j], &key)) {
            known[j + 1] = known[j];
            j--;
        }
        known[j + 1] = key;
    }
}

void enum_logic_process_by_time(enum_state_t *st,
                                const enum_obs_t *obs, int n_obs,
                                uint8_t miss_threshold,
                                enum_plan_t *plan)
{
    enum_known_t known[ENUM_MAX_NODES];
    int n_known = 0;
    int n_observed = 0;
    uint32_t old_holder[ENUM_MAX_NODES + 1];
    uint32_t new_holder[ENUM_MAX_NODES + 1];
    uint32_t new_boot_est[ENUM_MAX_NODES + 1];
    uint8_t new_miss[ENUM_MAX_NODES + 1];

    memcpy(old_holder, st->holder_uid, sizeof(old_holder));
    memset(new_holder, 0, sizeof(new_holder));
    memset(new_miss, 0, sizeof(new_miss));
    for (int id = 0; id <= ENUM_MAX_NODES; id++) {
        new_boot_est[id] = ENUM_BOOT_EST_NONE;
    }
    plan->num_assigns = 0;

    for (int id = 1; id <= ENUM_MAX_NODES; id++) {
        if ((st->holder_uid[id] != 0) && (n_known < ENUM_MAX_NODES)) {
            known[n_known].id = (uint8_t)id;
            known[n_known].miss = st->miss[id];
            known[n_known].observed = 0;
            known[n_known].uid = st->holder_uid[id];
            known[n_known].boot_est = st->holder_boot_est[id];
            known[n_known].arrival_ms = UINT32_MAX;
            n_known++;
        }
    }

    for (int i = 0; i < n_obs; i++) {
        if (obs[i].uid == 0) {
            continue;
        }
        int found = find_known_uid(known, n_known, obs[i].uid);
        if (found >= 0) {
            if ((known[found].observed == 0) ||
                (obs[i].arrival_ms < known[found].arrival_ms)) {
                known[found].id = obs[i].id;
                known[found].arrival_ms = obs[i].arrival_ms;
            }
            if ((obs[i].boot_est != ENUM_BOOT_EST_NONE) &&
                ((known[found].boot_est == ENUM_BOOT_EST_NONE) ||
                 (st->roster_locked == 0))) {
                known[found].boot_est = obs[i].boot_est;
            }
            known[found].miss = 0;
            known[found].observed = 1;
        } else if (n_known < ENUM_MAX_NODES) {
            known[n_known].id = obs[i].id;
            known[n_known].miss = 0;
            known[n_known].observed = 1;
            known[n_known].uid = obs[i].uid;
            known[n_known].boot_est = obs[i].boot_est;
            known[n_known].arrival_ms = obs[i].arrival_ms;
            n_known++;
        }
    }

    for (int i = 0; i < n_known; ) {
        if (known[i].observed == 0) {
            if (miss_threshold == 0) {
                for (int j = i; j + 1 < n_known; j++) {
                    known[j] = known[j + 1];
                }
                n_known--;
                continue;
            }
            if (known[i].miss < 0xFFU) {
                known[i].miss++;
            }
            if (known[i].miss >= miss_threshold) {
                for (int j = i; j + 1 < n_known; j++) {
                    known[j] = known[j + 1];
                }
                n_known--;
                continue;
            }
        } else {
            n_observed++;
        }
        i++;
    }

    sort_known_by_time(known, n_known);

    for (int i = 0; i < n_known; i++) {
        uint8_t desired_id = (uint8_t)(i + 1);
        new_holder[desired_id] = known[i].uid;
        new_boot_est[desired_id] = known[i].boot_est;
        new_miss[desired_id] = known[i].miss;

        if ((known[i].id != desired_id) &&
            (plan->num_assigns < ENUM_MAX_NODES)) {
            plan->assigns[plan->num_assigns].id = desired_id;
            plan->assigns[plan->num_assigns].uid = known[i].uid;
            plan->num_assigns++;
        }
    }

    memcpy(st->holder_uid, new_holder, sizeof(new_holder));
    memcpy(st->holder_boot_est, new_boot_est, sizeof(new_boot_est));
    memcpy(st->miss, new_miss, sizeof(new_miss));

    bool roster_full = (n_known == ENUM_MAX_NODES);
    bool roster_unchanged = (memcmp(old_holder, new_holder, sizeof(old_holder)) == 0);
    if (!roster_full) {
        st->stable_cycles = 0;
        st->roster_locked = 0;
    } else if ((plan->num_assigns == 0) && roster_unchanged &&
               (n_observed == ENUM_MAX_NODES)) {
        if (st->stable_cycles < 0xFFU) {
            st->stable_cycles++;
        }
        if (st->stable_cycles >= ENUM_TIME_STABLE_LOCK_CYCLES) {
            st->roster_locked = 1;
        }
    } else if (st->roster_locked == 0) {
        st->stable_cycles = 0;
    } else if (plan->num_assigns != 0) {
        st->stable_cycles = 0;
        st->roster_locked = 0;
    }

    plan->offer_id = lowest_free(st->holder_uid);
}
