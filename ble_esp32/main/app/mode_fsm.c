#include "mode_fsm.h"
#include "ble_message.h"
#include "motor_cmd.h"
#include "esp_log.h"

static const char *TAG = "MODE_FSM";

#define FINISHED_MS       600 /* Finished-state display duration: 600 ms */

/** @brief Per-button runtime data: current state + elapsed time in that state. */
typedef struct {
    fsm_state_t state;    /**< Current FSM state. */
    uint32_t    timer_ms; /**< Milliseconds spent in the current state. */
} mode_ctx_t;

static mode_ctx_t s_mode_ctx[FSM_MODE_COUNT];

/** @brief Map an fsm_state_t to its short string representation. */
static const char *state_name(fsm_state_t s) {
    switch (s) {
        case FSM_STATE_IDLE:     return "IDLE";
        case FSM_STATE_RUNNING:  return "RUNNING";
        case FSM_STATE_FINISHED: return "FINISHED";
        case FSM_STATE_ERROR:    return "ERROR";
        default:                 return "UNKNOWN";
    }
}

/** @brief Map an fsm_mode_t to its short string representation. */
static const char *mode_name(fsm_mode_t m) {
    return (m == FSM_MODE_RETURN) ? "RETURN" : "RANDOM";
}

/**
 * @brief Transition a mode to a new state and emit a JSON log over BLE/UART.
 *
 * @param m The mode to transition.
 * @param s The target state.
 */
static void enter_state(fsm_mode_t m, fsm_state_t s) {
    s_mode_ctx[m].state    = s;
    s_mode_ctx[m].timer_ms = 0;
    ble_message_send_fmt("{\"fsm\":\"%s\",\"state\":\"%s\"}\n",
                         mode_name(m), state_name(s));
}

/**
 * @brief Start a mode — issue the motor command and transition to RUNNING.
 *
 * @param m The mode to start.
 */
static void start_mode(fsm_mode_t m) {
    ESP_LOGI(TAG, "[MODE_FSM] Starting mode: %s", mode_name(m));
    if (m == FSM_MODE_RETURN) {
        motor_cmd_start_return();
    } else {
        motor_cmd_start_random();
    }
    enter_state(m, FSM_STATE_RUNNING);
}

/**
 * @brief Stop a mode — issue ESTOP and transition to IDLE.
 *
 * @param m The mode to stop.
 */
static void stop_mode(fsm_mode_t m) {
    motor_cmd_stop();
    enter_state(m, FSM_STATE_IDLE);
}


/**
 * @brief Initialise the mode FSM; both modes start in IDLE.
 *
 * Must be called after hal_ble_init() because it emits a BLE message.
 */
void mode_fsm_init(void) {
    for (int i = 0; i < FSM_MODE_COUNT; i++) {
        s_mode_ctx[i].state    = FSM_STATE_IDLE;
        s_mode_ctx[i].timer_ms = 0;
    }
    ble_message_send("{\"fsm\":\"init\",\"state\":\"IDLE/IDLE\"}\n");
}

/**
 * @brief Handle a button-press event for the given mode.
 *
 * IDLE / FINISHED → starts the mode (stops the other mode first if it is
 * RUNNING). RUNNING → stops the mode. ERROR → clears the error and retries
 * the mode; if the hardware fault persists the gateway will re-report it.
 */
void mode_fsm_on_button(fsm_mode_t mode) {
    if (mode >= FSM_MODE_COUNT) return;

    fsm_mode_t  other = (mode == FSM_MODE_RETURN) ? FSM_MODE_RANDOM : FSM_MODE_RETURN;
    fsm_state_t st    = s_mode_ctx[mode].state;

    ESP_LOGI(TAG, "----------------------------- FSM ----------------------------");
    ESP_LOGI(TAG, "button pressed: mode=%s current_state=%s",
             mode_name(mode), state_name(st));

    if (st == FSM_STATE_ERROR) {
        /* Clear the error and retry. Hardware faults (CAN bus-off, sensor
         * error) self-clear on recovery; execution faults (stall, timeout)
         * only clear on retry — the user pressing the button is the retry. */
        mode_fsm_clear_error(mode);
        ESP_LOGI(TAG, "  error cleared, retrying mode");
    }
    if (st == FSM_STATE_RUNNING) {
        stop_mode(mode);
        return;
    }

    /* At this point this button is IDLE, FINISHED, or just cleared from ERROR
     * → start it. Arbitration: if the other button is running, stop it first
     * (mutual exclusion / immediate switch). */
    if (s_mode_ctx[other].state == FSM_STATE_RUNNING) {
        stop_mode(other);
    }
    start_mode(mode);
}

/**
 * @brief Advance the FSM timers and evaluate automatic transitions.
 *
 * Must be called every CONTROL_LOOP_MS from the main loop.
 *
 * @param dt_ms Elapsed milliseconds since the last tick.
 */
void mode_fsm_tick(uint32_t dt_ms) {
    for (int i = 0; i < FSM_MODE_COUNT; i++) {
        mode_ctx_t *c = &s_mode_ctx[i];
        c->timer_ms += dt_ms;

        if (c->state == FSM_STATE_RUNNING) {
            /* Normal completion is driven solely by motor_cmd_is_done(): the
             * motor sequence finishes when every motor has arrived. There is no
             * whole-sequence timeout here — the gateway already bounds each
             * motor individually (per-motor timeout / stall detection) and
             * reports faults via mode_fsm_report_error(), so the queue always
             * drains and this state cannot hang. */
            if (motor_cmd_is_done()) {
                enter_state((fsm_mode_t)i, FSM_STATE_FINISHED);
            }
        } else if (c->state == FSM_STATE_FINISHED) {
            if (c->timer_ms >= FINISHED_MS) {
                enter_state((fsm_mode_t)i, FSM_STATE_IDLE);
            }
        }
    }
}

/**
 * @brief Return the current state of the given mode.
 *
 * @param mode The mode to query.
 * @return Current fsm_state_t; returns FSM_STATE_IDLE if mode is invalid.
 */
fsm_state_t mode_fsm_get_state(fsm_mode_t mode) {
    if (mode >= FSM_MODE_COUNT) return FSM_STATE_IDLE;
    return s_mode_ctx[mode].state;
}

/**
 * @brief Force the given mode into the ERROR state.
 *
 * Used to signal an external fault (e.g. motor stall, CAN bus-off).
 */
void mode_fsm_report_error(fsm_mode_t mode) {
    if (mode >= FSM_MODE_COUNT) return;
    enter_state(mode, FSM_STATE_ERROR);
}

/**
 * @brief Clear the ERROR state on the given mode and return it to IDLE.
 *
 * Has no effect if the mode is not currently in ERROR.
 */
void mode_fsm_clear_error(fsm_mode_t mode) {
    if (mode >= FSM_MODE_COUNT) return;
    if (s_mode_ctx[mode].state == FSM_STATE_ERROR) {
        enter_state(mode, FSM_STATE_IDLE);
    }
}
