#include "enum_manager.h"
#include "enum_logic.h"
#include "app_config.h"
#include "hal_can.h"

#include "esp_random.h"

#include <stdio.h>

#include "hal_system.h"

/* Window to collect ENUM_ACKs after broadcasting POLL/OFFER (covers the slaves'
 * uid backoff up to NODE_ID_ENUM_ACK_SPREAD_MS plus CAN time). */
#define ENUM_COLLECT_WINDOW_MS  400U
/* Cycle period: fast while still filling the roster, ~1 Hz once all 6 are in. */
#define ENUM_PERIOD_ACTIVE_MS   400U
#define ENUM_PERIOD_IDLE_MS    1000U
/* Roll-calls a held id may go unheard before its slot is freed. */
#define ENUM_MISS_THRESHOLD       3U
/* Cap on observations buffered per cycle (boards may re-ack). */
#define ENUM_MAX_OBS             24

typedef enum { ENUM_IDLE, ENUM_COLLECTING } enum_phase_t;

static enum_state_t s_state;
static enum_phase_t s_phase;
static uint32_t     s_nextCycleMs;
static uint32_t     s_collectUntilMs;
static uint32_t     s_pollSentMs;   /* when this cycle's POLL was broadcast */
static uint8_t      s_offerId;
static enum_obs_t   s_obs[ENUM_MAX_OBS];
static int          s_nObs;

static void send_poll(void)
{
    uint8_t d[1] = { 0 };
    hal_can_send(CAN_STD_ID_ENUM_POLL, d, 1, 10);
}

static void send_offer(uint8_t id)
{
    uint8_t d[1] = { id };
    hal_can_send(CAN_STD_ID_ENUM_OFFER, d, 1, 10);
}

static void send_assign(uint8_t id, uint32_t uid)
{
    uint8_t d[5];
    d[0] = id;
    d[1] = (uint8_t)(uid & 0xFFU);
    d[2] = (uint8_t)((uid >> 8) & 0xFFU);
    d[3] = (uint8_t)((uid >> 16) & 0xFFU);
    d[4] = (uint8_t)((uid >> 24) & 0xFFU);
    hal_can_send(CAN_STD_ID_ENUM_ASSIGN, d, 5, 10);
}

void enum_manager_init(void)
{
    enum_logic_init(&s_state);
    s_phase       = ENUM_IDLE;
    s_nextCycleMs = 1000U;
    s_offerId     = 1;   /* first cycle offers id 1 */
    s_nObs        = 0;
}

void enum_manager_on_ack(uint8_t id, uint32_t uid, uint32_t wait_tick)
{
    if ((s_phase == ENUM_COLLECTING) && (s_nObs < ENUM_MAX_OBS)) {
        s_obs[s_nObs].id  = id;
        s_obs[s_nObs].uid = uid;
        s_obs[s_nObs].arrival_ms = hal_system_get_tick_ms();
        /* The slave latched its boot age at this cycle's POLL broadcast (the
         * ACK carries that latch), so its boot instant on the master clock is
         * POLL send time - age, mod 2^24. Anchoring every report to the POLL
         * we sent keeps estimates comparable across cycles and across boards
         * regardless of ACK backoff/arrival jitter. wait_tick 0 = the slave
         * has no time info (legacy ACK or no POLL heard yet). */
        s_obs[s_nObs].boot_est = (wait_tick != 0U)
            ? ((s_pollSentMs - wait_tick) & 0xFFFFFFu)
            : ENUM_BOOT_EST_NONE;
        s_nObs++;
    }
}

uint8_t enum_manager_assigned_count(void)
{
    return enum_logic_assigned_count(&s_state);
}

uint8_t enum_manager_present_mask(void)
{
    uint8_t mask = 0;
    for (int id = 1; id <= ENUM_MAX_NODES; id++) {
        if (s_state.holder_uid[id] != 0) {
            mask |= (uint8_t)(1U << (id - 1));
        }
    }
    return mask;
}

void enum_manager_status(char *buf, int buflen)
{
    int off = snprintf(buf, (size_t)buflen, "ENUM assigned=%u offer=%u holders:",
                       (unsigned)enum_logic_assigned_count(&s_state),
                       (unsigned)s_offerId);
    /* Per id: uid and estimated boot instant (master clock, ms mod 2^24).
     * Adjacent boot@ deltas are the measured power-on stagger per cascade
     * stage — a delta near 0 means that stage's hardware delay is not
     * working and the pair is not distinguishable by time. */
    for (int id = 1; id <= ENUM_MAX_NODES && off < buflen; id++) {
        uint32_t u = s_state.holder_uid[id];
        if (u != 0) {
            uint32_t be = s_state.holder_boot_est[id];
            if (be != ENUM_BOOT_EST_NONE) {
                off += snprintf(buf + off, (size_t)(buflen - off),
                                " %d=%08lx/boot@%lums", id, (unsigned long)u,
                                (unsigned long)be);
            } else {
                off += snprintf(buf + off, (size_t)(buflen - off),
                                " %d=%08lx/boot@?", id, (unsigned long)u);
            }
        }
    }
    if (off < buflen) {
        off += snprintf(buf + off, (size_t)(buflen - off), " obs:");
    }
    for (int i = 0; i < s_nObs && off < buflen; i++) {
        if (s_obs[i].boot_est != ENUM_BOOT_EST_NONE) {
            off += snprintf(buf + off, (size_t)(buflen - off),
                            " %u:%08lx/boot@%lums", (unsigned)s_obs[i].id,
                            (unsigned long)s_obs[i].uid,
                            (unsigned long)s_obs[i].boot_est);
        } else {
            off += snprintf(buf + off, (size_t)(buflen - off),
                            " %u:%08lx/boot@?", (unsigned)s_obs[i].id,
                            (unsigned long)s_obs[i].uid);
        }
    }
}

void enum_manager_tick(uint32_t now_ms)
{
    if (s_phase == ENUM_IDLE) {
        if ((int32_t)(now_ms - s_nextCycleMs) >= 0) {
            /* Start a cycle: roll-call, and offer the lowest free id (if any). */
            s_nObs = 0;
            s_pollSentMs = hal_system_get_tick_ms();
            send_poll();

            if (s_offerId != 0) {
                send_offer(s_offerId);
            }
            s_collectUntilMs = now_ms + ENUM_COLLECT_WINDOW_MS;
            s_phase = ENUM_COLLECTING;
        }
        return;
    }

    /* ENUM_COLLECTING: wait out the window, then fold the answers in. */
    if ((int32_t)(now_ms - s_collectUntilMs) >= 0) {
        enum_plan_t plan;
        // enum_logic_process(&s_state, s_obs, s_nObs,
        //                    ENUM_MISS_THRESHOLD, esp_random(), &plan);

        enum_logic_process_by_time(&s_state, s_obs, s_nObs,
                                   ENUM_MISS_THRESHOLD, &plan);
        for (int i = 0; i < plan.num_assigns; i++) {
            send_assign(plan.assigns[i].id, plan.assigns[i].uid);
             if (i + 1 < plan.num_assigns) {
                hal_delay_ms(15);
            }
        }
        s_offerId = plan.offer_id;

        uint32_t period = (enum_logic_assigned_count(&s_state) >= ENUM_MAX_NODES)
                              ? ENUM_PERIOD_IDLE_MS
                              : ENUM_PERIOD_ACTIVE_MS;
        s_nextCycleMs = now_ms + period;
        s_phase = ENUM_IDLE;
    }
}
