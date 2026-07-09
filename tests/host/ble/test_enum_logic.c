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

/* Production path: smaller boot_est means the board powered earlier, so it
 * receives the lower physical-order id. */
static void test_by_time_orders_ascending_boot_est(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t obs[] = {
        { 1, 0xA1, 30, 1000 },
        { 1, 0xB2, 20, 970 },
        { 1, 0xC3, 10, 985 },
    };
    enum_plan_t p = run_time(&st, obs, 3);

    CHECK(holds(&st, 1, 0xB2), "by-time: earliest boot gets id 1");
    CHECK(holds(&st, 2, 0xC3), "by-time: middle boot gets id 2");
    CHECK(holds(&st, 3, 0xA1), "by-time: latest boot gets id 3");
    CHECK(st.holder_boot_est[1] == 970, "id 1 stores boot_est");
    CHECK(st.holder_boot_est[2] == 985, "id 2 stores boot_est");
    CHECK(st.holder_boot_est[3] == 1000, "id 3 stores boot_est");
    CHECK(p.num_assigns == 2, "by-time: non-id1 boards get assign actions");
}

/* Before a full roster locks, a later observation with an earlier boot estimate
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
        { 2, 0xB2, 21, 960 },
    };
    enum_plan_t p = run_time(&st, second, 2);

    CHECK(holds(&st, 1, 0xB2), "late earlier-powered board moves to id 1");
    CHECK(holds(&st, 2, 0xA1), "old board moves to id 2");
    CHECK(p.num_assigns == 2, "renumber emits assign for both changed ids");
}

/* Boot estimates from different cycles stay comparable: a board carried from a
 * previous cycle (not observed now) keeps its stored boot_est and is ordered
 * against fresh observations by that value, not by when it was last heard. */
static void test_by_time_carried_board_compares_across_cycles(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t first[] = {
        { 1, 0xA1, 10, 500 },
        { 1, 0xB2, 11, 530 },
    };
    run_time(&st, first, 2);
    CHECK(holds(&st, 1, 0xA1) && holds(&st, 2, 0xB2), "initial order A,B");

    /* Next cycle: A misses the roll-call (carried), a new board C reports an
     * earlier boot than B but later than A. */
    enum_obs_t second[] = {
        { 2, 0xB2, 20, 530 },
        { 1, 0xC3, 21, 515 },
    };
    run_time(&st, second, 2);
    CHECK(holds(&st, 1, 0xA1), "carried A keeps id 1 by stored boot_est");
    CHECK(holds(&st, 2, 0xC3), "new C slots between A and B");
    CHECK(holds(&st, 3, 0xB2), "B moves to id 3");
}

/* The 24-bit boot_est wraps mod 2^24; ordering must use the signed circular
 * difference, so a board just before the wrap sorts earlier than one just
 * after it. */
static void test_by_time_boot_est_wraparound(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t obs[] = {
        { 1, 0xA1, 10, 0x000010 },   /* booted just after the wrap   */
        { 1, 0xB2, 11, 0xFFFFF0 },   /* booted just before the wrap  */
    };
    run_time(&st, obs, 2);

    CHECK(holds(&st, 1, 0xB2), "wrap: pre-wrap boot sorts first");
    CHECK(holds(&st, 2, 0xA1), "wrap: post-wrap boot sorts second");
}

/* If two boards report the same boot estimate, physical order is no longer
 * knowable from timing; the implementation falls back to UID order. */
static void test_by_time_equal_boot_est_falls_back_to_uid(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t obs[] = {
        { 1, 0x30, 10, 1000 },
        { 1, 0x10, 11, 1000 },
        { 1, 0x20, 12, 1000 },
    };
    run_time(&st, obs, 3);

    CHECK(holds(&st, 1, 0x10), "equal boot_est: lowest uid gets id 1");
    CHECK(holds(&st, 2, 0x20), "equal boot_est: middle uid gets id 2");
    CHECK(holds(&st, 3, 0x30), "equal boot_est: highest uid gets id 3");
}

/* Legacy 5-byte ACKs (or a slave that has not heard a POLL yet) carry no time
 * info: boot_est is ENUM_BOOT_EST_NONE. In that case by-time cannot know
 * physical order, so it uses ACK arrival order as the compatibility fallback,
 * after all time-carrying boards. */
static void test_by_time_no_time_info_falls_back_to_arrival_order(void)
{
    enum_state_t st; enum_logic_init(&st);
    enum_obs_t obs[] = {
        { 1, 0xA1, 30, ENUM_BOOT_EST_NONE },
        { 1, 0xB2, 10, ENUM_BOOT_EST_NONE },
        { 1, 0xC3, 20, ENUM_BOOT_EST_NONE },
    };
    run_time(&st, obs, 3);

    CHECK(holds(&st, 1, 0xB2), "no time info: earliest arrival gets id 1");
    CHECK(holds(&st, 2, 0xC3), "no time info: next arrival gets id 2");
    CHECK(holds(&st, 3, 0xA1), "no time info: latest arrival gets id 3");

    /* A board WITH a boot estimate always sorts before untimed boards. */
    enum_obs_t mixed[] = {
        { 1, 0xA1, 40, ENUM_BOOT_EST_NONE },
        { 2, 0xB2, 41, ENUM_BOOT_EST_NONE },
        { 3, 0xC3, 42, ENUM_BOOT_EST_NONE },
        { 4, 0xD4, 43, 5000 },
    };
    run_time(&st, mixed, 4);
    CHECK(holds(&st, 1, 0xD4), "timed board sorts before all untimed boards");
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
    RUN(test_by_time_orders_ascending_boot_est);
    RUN(test_by_time_late_board_can_renumber_before_lock);
    RUN(test_by_time_carried_board_compares_across_cycles);
    RUN(test_by_time_boot_est_wraparound);
    RUN(test_by_time_equal_boot_est_falls_back_to_uid);
    RUN(test_by_time_no_time_info_falls_back_to_arrival_order);
    return SUMMARY();
}
