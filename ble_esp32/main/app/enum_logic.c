#include "enum_logic.h"

#include <stdbool.h>
#include <string.h>

#define ENUM_TIME_STABLE_LOCK_CYCLES 3U

typedef struct {
    uint8_t  id;
    uint8_t  miss;
    uint8_t  observed;
    uint32_t uid;
    uint32_t wait_tick;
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
    uint32_t new_wait_tick[ENUM_MAX_NODES + 1];
    uint8_t  new_miss[ENUM_MAX_NODES + 1];
    memset(new_holder, 0, sizeof(new_holder));
    memset(new_wait_tick, 0, sizeof(new_wait_tick));
    memset(new_miss, 0, sizeof(new_miss));

    uint32_t relocate[ENUM_MAX_NODES];
    int      n_reloc = 0;

    for (int id = 1; id <= ENUM_MAX_NODES; id++) {
        if (n_claim[id] >= 1) {
            int keep = (n_claim[id] == 1) ? 0 : (int)(rnd % (uint32_t)n_claim[id]);
            new_holder[id] = claimers[id][keep];
            new_miss[id] = 0;
            for (int k = 0; k < n_claim[id]; k++) {
                if (k != keep) {
                    relocate[n_reloc++] = claimers[id][k];
                }
            }
        } else {
            uint32_t old = st->holder_uid[id];
            if (old != 0 && !uid_observed(obs, n_obs, old) &&
                (uint8_t)(st->miss[id] + 1) < miss_threshold) {
                new_holder[id] = old;
                new_wait_tick[id] = st->holder_wait_tick[id];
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
    memcpy(st->holder_wait_tick, new_wait_tick, sizeof(new_wait_tick));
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

static uint8_t find_holder_id(const enum_state_t *st, uint32_t uid)
{
    if (uid == 0) {
        return 0;
    }
    for (int id = 1; id <= ENUM_MAX_NODES; id++) {
        if (st->holder_uid[id] == uid) {
            return (uint8_t)id;
        }
    }
    return 0;
}

static void plan_add_assign(enum_plan_t *plan, uint8_t id, uint32_t uid)
{
    if (id < 1 || id > ENUM_MAX_NODES || uid == 0) {
        return;
    }
    for (int i = 0; i < plan->num_assigns; i++) {
        if (plan->assigns[i].uid == uid) {
            plan->assigns[i].id = id;
            return;
        }
    }
    if (plan->num_assigns < ENUM_MAX_NODES) {
        plan->assigns[plan->num_assigns].id = id;
        plan->assigns[plan->num_assigns].uid = uid;
        plan->num_assigns++;
    }
}

static bool known_should_swap(const enum_known_t *left, const enum_known_t *right)
{
    if ((left->wait_tick != 0) && (right->wait_tick != 0)) {
        if (left->wait_tick != right->wait_tick) {
            return left->wait_tick < right->wait_tick;
        }
    } else if ((left->wait_tick == 0) && (right->wait_tick == 0)) {
        if (left->arrival_ms != right->arrival_ms) {
            return left->arrival_ms > right->arrival_ms;
        }
    } else {
        return (left->wait_tick == 0) && (right->wait_tick != 0);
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
    uint32_t old_holder[ENUM_MAX_NODES + 1];
    enum_known_t new_nodes[ENUM_MAX_NODES];
    uint8_t observed[ENUM_MAX_NODES + 1];
    uint8_t correct_id_seen[ENUM_MAX_NODES + 1];
    int n_new = 0;
    int n_observed_known = 0;

    memcpy(old_holder, st->holder_uid, sizeof(old_holder));
    memset(observed, 0, sizeof(observed));
    memset(correct_id_seen, 0, sizeof(correct_id_seen));
    plan->num_assigns = 0;

    for (int i = 0; i < n_obs; i++) {
        if (obs[i].uid == 0) {
            continue;
        }
        uint8_t holder_id = find_holder_id(st, obs[i].uid);
        if (holder_id != 0) {
            observed[holder_id] = 1;
            if (obs[i].id == holder_id) {
                correct_id_seen[holder_id] = 1;
            }
            if ((obs[i].wait_tick != 0) && (st->holder_wait_tick[holder_id] == 0)) {
                st->holder_wait_tick[holder_id] = obs[i].wait_tick;
            }
            continue;
        }

        int found = find_known_uid(new_nodes, n_new, obs[i].uid);
        if (found >= 0) {
            if (obs[i].arrival_ms < new_nodes[found].arrival_ms) {
                new_nodes[found].id = obs[i].id;
                new_nodes[found].arrival_ms = obs[i].arrival_ms;
            }
            if ((new_nodes[found].wait_tick == 0) && (obs[i].wait_tick != 0)) {
                new_nodes[found].wait_tick = obs[i].wait_tick;
            }
        } else if (n_new < ENUM_MAX_NODES) {
            new_nodes[n_new].id = obs[i].id;
            new_nodes[n_new].miss = 0;
            new_nodes[n_new].observed = 1;
            new_nodes[n_new].uid = obs[i].uid;
            new_nodes[n_new].wait_tick = obs[i].wait_tick;
            new_nodes[n_new].arrival_ms = obs[i].arrival_ms;
            n_new++;
        }
    }

    for (int id = 1; id <= ENUM_MAX_NODES; id++) {
        if (st->holder_uid[id] == 0) {
            st->miss[id] = 0;
            continue;
        }
        if (observed[id]) {
            st->miss[id] = 0;
            n_observed_known++;
            if (!correct_id_seen[id]) {
                plan_add_assign(plan, (uint8_t)id, st->holder_uid[id]);
            }
        } else if (st->miss[id] < 0xFFU) {
            st->miss[id]++;
        }
    }

    sort_known_by_time(new_nodes, n_new);

    for (int i = 0; i < n_new; i++) {
        uint8_t free_id = lowest_free(st->holder_uid);
        if (free_id == 0) {
            break;
        }

        st->holder_uid[free_id] = new_nodes[i].uid;
        st->holder_wait_tick[free_id] = new_nodes[i].wait_tick;
        st->miss[free_id] = 0;

        if (new_nodes[i].id != free_id) {
            plan_add_assign(plan, free_id, new_nodes[i].uid);
        }
    }

    bool roster_full = (enum_logic_assigned_count(st) == ENUM_MAX_NODES);
    bool roster_unchanged = (memcmp(old_holder, st->holder_uid, sizeof(old_holder)) == 0);
    if (roster_full && roster_unchanged && (plan->num_assigns == 0) &&
        (n_observed_known == ENUM_MAX_NODES)) {
        if (st->stable_cycles < 0xFFU) {
            st->stable_cycles++;
        }
        if (st->stable_cycles >= ENUM_TIME_STABLE_LOCK_CYCLES) {
            st->roster_locked = 1;
        }
    } else {
        if (plan->num_assigns != 0) {
            st->roster_locked = 0;
        }
        st->stable_cycles = 0;
    }

    (void)miss_threshold;
    plan->offer_id = lowest_free(st->holder_uid);
}
