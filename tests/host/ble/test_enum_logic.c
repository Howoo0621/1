/*
 * Host unit tests for the master-driven node-id assignment logic (enum_logic.c).
 *
 * Drives the pure assignment function with synthetic ENUM_ACK observations and
 * checks the resulting roster + ASSIGN plan: fresh fill, thundering-herd (all
 * boards claim id 1 -> 1..6), 2-way collision random-keep, missing-board slot
 * free + refill, dropped-roll-call carry-over, and a stable steady state.
 */
#include "minunit.h"
#include "enum_logic.h"

#include <string.h>

#define MISS_THRESHOLD 3u

/* Helper: run one cycle with the given observations and a fixed rnd. */
static enum_plan_t run(enum_state_t *st, const enum_obs_t *obs, int n, uint32_t rnd)
{
    enum_plan_t plan;
    memset(&plan, 0, sizeof(plan));
    enum_logic_process(st, obs, n, MISS_THRESHOLD, rnd, &plan);
    return plan;
}

/* Helper: run one cycle through the production by-time assignment path. */
static enum_plan_t run_time(enum_state_t *st, const enum_obs_t *obs, int n)
{
    enum_plan_t plan;
    memset(&plan, 0, sizeof(plan));
    enum_logic_process_by_time(st, obs, n, MISS_THRESHOLD, &plan);
    return plan;
}

/* True if uid currently holds id in the state. */
static int holds(const enum_state_t *st, uint8_t id, uint32_t uid)
{
    return (id >= 1 && id <= ENUM_MAX_NODES && st->holder_uid[id] == uid);
}

/* Empty roster: nothing assigned, offer id 1. */
static void test_empty_offers_one(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_plan_t p = run(&st, NULL, 0, 0);
    CHECK(p.offer_id == 1, "empty roster offers id 1");
    CHECK(p.num_assigns == 0, "empty roster: no assigns");
    CHECK(enum_logic_assigned_count(&st) == 0, "empty roster: 0 assigned");
}

/* One board takes the offered id 1, then the master offers 2. */
static void test_single_claim(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t obs[] = { { 1, 0xAAAA } };
    enum_plan_t p = run(&st, obs, 1, 0);
    CHECK(holds(&st, 1, 0xAAAA), "board AAAA holds id 1");
    CHECK(p.num_assigns == 0, "clean single claim: no assign");
    CHECK(p.offer_id == 2, "next offer is id 2");
}

/* Thundering herd: all 6 boards claim the offered id 1 in one cycle. One keeps
 * 1, the other five are reassigned to 2..6; the roster is then full. */
static void test_thundering_herd(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t obs[6];
    for (int i = 0; i < 6; i++) { obs[i].id = 1; obs[i].uid = 0x100u + (uint32_t)i; }
    enum_plan_t p = run(&st, obs, 6, 0 /* keep index 0 -> uid 0x100 */);

    CHECK(holds(&st, 1, 0x100u), "rnd=0 keeps first claimer on id 1");
    CHECK(p.num_assigns == 5, "five boards reassigned");
    CHECK(enum_logic_assigned_count(&st) == 6, "all six assigned in one cycle");
    CHECK(p.offer_id == 0, "roster full: no further offer");

    /* every uid 0x100..0x105 holds exactly one distinct id in 1..6 */
    int seen[7] = { 0 };
    for (uint32_t u = 0x100u; u <= 0x105u; u++) {
        int found = 0;
        for (int id = 1; id <= 6; id++) {
            if (st.holder_uid[id] == u) { found++; seen[id]++; }
        }
        CHECK(found == 1, "each board holds exactly one id");
    }
    int unique = 1;
    for (int id = 1; id <= 6; id++) { if (seen[id] != 1) unique = 0; }
    CHECK(unique, "ids 1..6 each held by exactly one board");
}

/* Two boards both claim the offered id; one keeps it, the other is reassigned.
 * The random tiebreak picks which one stays. */
static void test_two_way_collision_random_keep(void)
{
    /* rnd selects keep index = rnd % 2. rnd=0 -> keep first (uid 0x11). */
    {
        enum_state_t st; enum_logic_init(&st);
        enum_obs_t obs[] = { { 1, 0x11 }, { 1, 0x22 } };
        enum_plan_t p = run(&st, obs, 2, 0);
        CHECK(holds(&st, 1, 0x11), "rnd=0: uid 0x11 keeps id 1");
        CHECK(p.num_assigns == 1 && p.assigns[0].uid == 0x22 && p.assigns[0].id == 2,
              "rnd=0: uid 0x22 reassigned to id 2");
    }
    {
        enum_state_t st; enum_logic_init(&st);
        enum_obs_t obs[] = { { 1, 0x11 }, { 1, 0x22 } };
        enum_plan_t p = run(&st, obs, 2, 1);   /* keep index 1 -> uid 0x22 */
        CHECK(holds(&st, 1, 0x22), "rnd=1: uid 0x22 keeps id 1");
        CHECK(p.num_assigns == 1 && p.assigns[0].uid == 0x11,
              "rnd=1: uid 0x11 is the one reassigned");
    }
}

/* A board missing for >= threshold roll-calls has its slot freed and re-offered;
 * other boards keep their ids untouched. */
static void test_missing_board_freed_and_refilled(void)
{
    enum_state_t st; enum_logic_init(&st);
    /* assign 1->A, 2->B */
    enum_obs_t a[] = { { 1, 0xA }, { 2, 0xB } };
    run(&st, a, 2, 0);
    CHECK(holds(&st, 1, 0xA) && holds(&st, 2, 0xB), "A=1, B=2 assigned");

    /* B drops: only A answers. B is carried for threshold-1 cycles, then freed
     * on the THRESHOLD'th consecutive miss. */
    enum_obs_t only_a[] = { { 1, 0xA } };
    enum_plan_t p = run(&st, only_a, 1, 0);   /* miss 1 */
    CHECK(holds(&st, 2, 0xB), "B carried over after 1 missed roll-call");
    CHECK(holds(&st, 1, 0xA), "A untouched while B is missing");
    p = run(&st, only_a, 1, 0);               /* miss 2 -> still within budget */
    CHECK(holds(&st, 2, 0xB), "B still carried after 2 missed roll-calls");
    p = run(&st, only_a, 1, 0);               /* miss 3 == threshold -> freed */
    CHECK(st.holder_uid[2] == 0, "B's slot freed on the threshold'th miss");
    CHECK(holds(&st, 1, 0xA), "A still holds id 1 (never renumbered)");
    CHECK(p.offer_id == 2, "freed id 2 is offered again");

    /* A new board takes the freed id 2. */
    enum_obs_t refill[] = { { 1, 0xA }, { 2, 0xC } };
    p = run(&st, refill, 2, 0);
    CHECK(holds(&st, 2, 0xC), "new board C refills id 2");
    CHECK(p.offer_id == 3, "next offer moves on to id 3");
}

/* A single dropped roll-call (below threshold) does not disturb the roster. */
static void test_dropped_rollcall_tolerated(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t both[] = { { 1, 0xA }, { 2, 0xB } };
    run(&st, both, 2, 0);
    enum_obs_t only_a[] = { { 1, 0xA } };
    enum_plan_t p = run(&st, only_a, 1, 0);
    CHECK(holds(&st, 2, 0xB), "B survives a single missed roll-call");
    CHECK(p.num_assigns == 0, "no reassignment on a transient miss");
}

/* Steady state: all six answer their own ids — no assigns, no offer, no churn. */
static void test_stable_steady_state(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t obs[6];
    for (int i = 0; i < 6; i++) { obs[i].id = (uint8_t)(i + 1); obs[i].uid = 0x10u + (uint32_t)i; }
    run(&st, obs, 6, 0);
    enum_plan_t p = run(&st, obs, 6, 12345);   /* second identical cycle */
    CHECK(p.num_assigns == 0, "steady state: no reassignments");
    CHECK(p.offer_id == 0, "steady state: nothing offered");
    CHECK(enum_logic_assigned_count(&st) == 6, "steady state: 6 held");
    for (int i = 0; i < 6; i++) {
        CHECK(holds(&st, (uint8_t)(i + 1), 0x10u + (uint32_t)i), "each id stable");
    }
}

/* Production path: larger wait_tick means the board powered earlier, so it
 * receives the lower physical-order id. */
static void test_by_time_orders_descending_wait_tick(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t obs[] = {
        { 1, 0xA1, 30, 1000 },
        { 1, 0xB2, 20, 1030 },
        { 1, 0xC3, 10, 1015 },
    };
    enum_plan_t p = run_time(&st, obs, 3);

    CHECK(holds(&st, 1, 0xB2), "by-time: largest tick gets id 1");
    CHECK(holds(&st, 2, 0xC3), "by-time: middle tick gets id 2");
    CHECK(holds(&st, 3, 0xA1), "by-time: smallest tick gets id 3");
    CHECK(st.holder_wait_tick[1] == 1030, "id 1 stores tick");
    CHECK(st.holder_wait_tick[2] == 1015, "id 2 stores tick");
    CHECK(st.holder_wait_tick[3] == 1000, "id 3 stores tick");
    CHECK(p.num_assigns == 2, "by-time: non-id1 boards get assign actions");
}

/* Before a full roster locks, a later observation with an earlier power-on tick
 * can correct an already-assigned id. This is what keeps a missed first ACK from
 * permanently locking the wrong physical order. */
static void test_by_time_late_board_can_renumber_before_lock(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t first[] = {
        { 1, 0xA1, 10, 1000 },
    };
    run_time(&st, first, 1);
    CHECK(holds(&st, 1, 0xA1), "initial single board gets id 1");

    enum_obs_t second[] = {
        { 1, 0xA1, 20, 1000 },
        { 2, 0xB2, 21, 1040 },
    };
    enum_plan_t p = run_time(&st, second, 2);

    CHECK(holds(&st, 1, 0xB2), "late earlier-powered board moves to id 1");
    CHECK(holds(&st, 2, 0xA1), "old board moves to id 2");
    CHECK(p.num_assigns == 2, "renumber emits assign for both changed ids");
}

/* If two boards report the same wait_tick, physical order is no longer
 * knowable from timing; the implementation falls back to UID order. */
static void test_by_time_equal_tick_falls_back_to_uid(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t obs[] = {
        { 1, 0x30, 10, 1000 },
        { 1, 0x10, 11, 1000 },
        { 1, 0x20, 12, 1000 },
    };
    run_time(&st, obs, 3);

    CHECK(holds(&st, 1, 0x10), "equal tick: lowest uid gets id 1");
    CHECK(holds(&st, 2, 0x20), "equal tick: middle uid gets id 2");
    CHECK(holds(&st, 3, 0x30), "equal tick: highest uid gets id 3");
}

/* Legacy 5-byte ACKs have wait_tick=0. In that case by-time cannot know
 * physical order, so it uses ACK arrival order as the compatibility fallback. */
static void test_by_time_zero_tick_falls_back_to_arrival_order(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t obs[] = {
        { 1, 0xA1, 30, 0 },
        { 1, 0xB2, 10, 0 },
        { 1, 0xC3, 20, 0 },
    };
    run_time(&st, obs, 3);

    CHECK(holds(&st, 1, 0xB2), "zero tick: earliest arrival gets id 1");
    CHECK(holds(&st, 2, 0xC3), "zero tick: next arrival gets id 2");
    CHECK(holds(&st, 3, 0xA1), "zero tick: latest arrival gets id 3");
}

/* Broadcast app OTA makes slaves reboot into the app with id=UNSET. They
 * report id 0 on POLL; the master should match the old UID roster and assign
 * each board back to its previous id without waiting for old holders to time
 * out and without accepting a new OFFER collision. */
static void test_by_time_unset_uid_rejoins_old_roster(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t initial[] = {
        { 1, 0xA1, 10, 1060 },
        { 2, 0xB2, 11, 1050 },
        { 3, 0xC3, 12, 1040 },
        { 4, 0xD4, 13, 1030 },
        { 5, 0xE5, 14, 1020 },
        { 6, 0xF6, 15, 1010 },
    };
    run_time(&st, initial, 6);

    enum_obs_t rebooted[] = {
        { 0, 0xA1, 20, 1060 },
        { 0, 0xB2, 21, 1050 },
        { 0, 0xC3, 22, 1040 },
        { 0, 0xD4, 23, 1030 },
        { 0, 0xE5, 24, 1020 },
        { 0, 0xF6, 25, 1010 },
    };
    enum_plan_t p = run_time(&st, rebooted, 6);

    CHECK(enum_logic_assigned_count(&st) == 6, "unset rejoin: roster remains full");
    CHECK(p.offer_id == 0, "unset rejoin: no offer while old roster is present");
    CHECK(p.num_assigns == 6, "unset rejoin: every id=0 node gets its old assign");
    for (int id = 1; id <= 6; id++) {
        CHECK(st.holder_uid[id] == initial[id - 1].uid, "unset rejoin: old UID keeps old id");
        CHECK(p.assigns[id - 1].id == (uint8_t)id, "unset rejoin: assign id matches slot");
        CHECK(p.assigns[id - 1].uid == initial[id - 1].uid, "unset rejoin: assign targets old UID");
    }
}

int main(void)
{
    printf("test_enum_logic\n");
    RUN(test_empty_offers_one);
    RUN(test_single_claim);
    RUN(test_thundering_herd);
    RUN(test_two_way_collision_random_keep);
    RUN(test_missing_board_freed_and_refilled);
    RUN(test_dropped_rollcall_tolerated);
    RUN(test_stable_steady_state);
    RUN(test_by_time_orders_descending_wait_tick);
    RUN(test_by_time_late_board_can_renumber_before_lock);
    RUN(test_by_time_equal_tick_falls_back_to_uid);
    RUN(test_by_time_zero_tick_falls_back_to_arrival_order);
    RUN(test_by_time_unset_uid_rejoins_old_roster);
    return SUMMARY();
}
