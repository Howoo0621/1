#include "control_protection.h"
#include "app_config.h"
#include "system_state.h"

static uint32_t s_lastCmdMs = 0U;
static uint32_t s_overCurrentMs = 0U;
static uint32_t s_stallMs = 0U;
static uint16_t s_stallAnchor = 0U;   /* shaft angle (centi-deg) at the stall window start */
static uint16_t s_motionGraceMs = 0U; /* remaining post-command stall-detection grace */
static uint8_t s_overCurrent = 0U;
static uint8_t s_stall = 0U;
static uint8_t s_cmdTimeout = 0U;

void ControlProtectionInit(void)
{
    s_lastCmdMs = 0U;
    s_overCurrentMs = 0U;
    s_stallMs = 0U;
    s_stallAnchor = 0U;
    s_motionGraceMs = 0U;
    s_overCurrent = 0U;
    s_stall = 0U;
    s_cmdTimeout = 0U;
}

void ControlProtectionSetCommandTimestamp(uint32_t nowMs)
{
    s_lastCmdMs = nowMs;
    s_cmdTimeout = 0U;
}

void ControlProtectionOnMotionCommand(void)
{
    /* Stall RECOVERY re-arm: a new motion command drops any stall window that
     * accumulated against the PREVIOUS command (typically the jam that just
     * faulted and stopped the motor) and grants STALL_RECOVERY_GRACE_MS of
     * anchored grace, because a restart from standstill draws near-stall
     * current while breaking static friction. Without this the detector can
     * re-trip on the stale window and a stalled node never accepts a new
     * command. Deliberately NOT called for query/estop/config frames — only a
     * real motion command may loosen the protection — and overcurrent is left
     * untouched: that is a hard electrical limit, not a motion judgement. */
    s_motionGraceMs = STALL_RECOVERY_GRACE_MS;
    s_stallMs = 0U;
    s_stall = 0U;
}

void ControlProtectionClear(void)
{
    s_overCurrentMs = 0U;
    s_stallMs = 0U;
    s_overCurrent = 0U;
    s_stall = 0U;
}

void ControlProtectionUpdate(uint16_t currentMa, uint16_t angleDeg)
{
    uint32_t nowMs = SystemStateGetUptimeMs();

    if ((nowMs - s_lastCmdMs) > DEFAULT_TIMEOUT_MS)
    {
        s_cmdTimeout = 1U;
    }

    if (currentMa >= OVERCURRENT_LIMIT_MA)
    {
        s_overCurrentMs += CONTROL_LOOP_MS;
        if (s_overCurrentMs >= OVERCURRENT_TRIP_MS)
        {
            s_overCurrent = 1U;
        }
    }
    else
    {
        s_overCurrentMs = 0U;
        s_overCurrent = 0U;
    }

    /* Current-based stall: drawing >= STALL_CURRENT_LIMIT_MA while making no net
     * headway. angleDeg is the mapped shaft angle in CENTI-degrees. The shaft
     * must advance >= STALL_CURRENT_PROGRESS_CENTIDEG (re-anchoring each time it
     * does); only if it fails to for STALL_CURRENT_TRIP_MS is it judged jammed.
     * Tracking NET progress against an anchor — not a per-cycle / whole-degree
     * compare — stops a slow-but-moving command (which on this motor draws
     * near-stall current while breaking static friction) from a false stall,
     * while a shaft truly pinned against an end stop still trips in 500 ms.
     * The threshold sits above encoder jitter so a real jam is not masked. */
    if (s_motionGraceMs > 0U)
    {
        /* Post-command grace (see ControlProtectionOnMotionCommand): keep the
         * window anchored to wherever the shaft is so the 500 ms judgement
         * starts fresh when the grace runs out. */
        s_motionGraceMs = (s_motionGraceMs > CONTROL_LOOP_MS)
                              ? (uint16_t)(s_motionGraceMs - CONTROL_LOOP_MS)
                              : 0U;
        s_stallAnchor = angleDeg;
        s_stallMs = 0U;
        s_stall = 0U;
    }
    else if (currentMa >= STALL_CURRENT_LIMIT_MA)
    {
        uint16_t moved = (angleDeg >= s_stallAnchor)
                             ? (uint16_t)(angleDeg - s_stallAnchor)
                             : (uint16_t)(s_stallAnchor - angleDeg);
        if (moved >= STALL_CURRENT_PROGRESS_CENTIDEG)
        {
            s_stallAnchor = angleDeg;
            s_stallMs = 0U;
            s_stall = 0U;
        }
        else
        {
            s_stallMs += CONTROL_LOOP_MS;
            if (s_stallMs >= STALL_CURRENT_TRIP_MS)
            {
                s_stall = 1U;
            }
        }
    }
    else
    {
        s_stallAnchor = angleDeg;
        s_stallMs = 0U;
        s_stall = 0U;
    }
}

uint8_t ControlProtectionIsOverCurrent(void)
{
    return s_overCurrent;
}

uint8_t ControlProtectionIsStall(void)
{
    return s_stall;
}

uint8_t ControlProtectionIsCommandTimeout(void)
{
    return s_cmdTimeout;
}
