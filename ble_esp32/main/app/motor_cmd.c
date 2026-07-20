#include "motor_cmd.h"
#include "gateway.h"
#include "height_map.h"
#include "hal_system.h"
#include "esp_random.h"
#include "esp_log.h"

static const char *TAG = "MOTOR_CMD";

static void submit_angles(const float angles[6]);  /* defined below */

/* ===================================================================
 * Data tables — to change angles / timing, edit only this section ↓.
 * =================================================================== */

/** @brief One step in the ball-return multi-step sequence. */
typedef struct {
    float    angles[6];   /**< Target angle per motor (degrees), -1 = motor not involved. */
    uint32_t hold_ms;     /**< Hold time after arrival (ms). */
} return_step_t;

#define RETURN_STEP_COUNT 3
#define RETURN_CYCLE_MIN  1       /* Minimum 1 complete cycle */

static const return_step_t RETURN_STEPS[RETURN_STEP_COUNT] = {
    /* Step 1: raise motors 3&4, lower 5&6 to the top → ball drops out of the hole */
    [0] = {
        .angles  = {-1,  -1,   71.5f, 71.5f, 1.5f, 1.5f},
        .hold_ms = 500
    },
    /* Step 2: raise motor 5, lower 1-4 to level → ball rolls to the left */
    [1] = {
        .angles  = {39,  39,   58,    58,    71.5f, -1},
        .hold_ms = 500
    },
    /* Step 3: raise motor 6 → ball returns */
    [2] = {
        .angles  = {-1,  -1,   -1,    -1,    -1,    71.5f},
        .hold_ms = 800
    },
};

/** @brief One terrain preset: six motor target angles. */
typedef struct {
    float angles[6];   /**< Target angle per motor (degrees). */
} terrain_preset_t;

#define TERRAIN_PRESET_COUNT 3    /* Number of presets in the table */

static const terrain_preset_t TERRAIN_PRESETS[TERRAIN_PRESET_COUNT] = {
    [0] = { .angles = {39,    39,    33,    31.5f, 28.5f, 26.4f} },

    [1] = { .angles = {60,    57,    58,    55,    61.5f, 53.4f} },
    
    [2] = { .angles = {29,    25.4f, 17.5f, 13,    5.5f,  4.96f} },
};

/* ===================================================================
 * End of data tables
 * =================================================================== */

/** @brief Internal command mode. */
typedef enum {
    CMD_IDLE = 0,   /**< No active command. */
    CMD_RETURN,     /**< Ball-return sequence in progress. */
    CMD_RANDOM,     /**< Random-terrain drive in progress. */
} cmd_mode_t;

static cmd_mode_t s_mode         = CMD_IDLE;
static uint8_t    s_return_step  = 0;
static uint8_t    s_return_cycle = 0;
static uint8_t    s_preset_index = 0;
static uint32_t   s_hold_timer   = 0;
static bool       s_done         = false;

/**
 * @brief Convert an array of motor angles to heights and submit them to the
 *        gateway queue as a single coordinated command.
 *
 * @param angles  Target angle per motor (degrees); -1 = skip that motor.
 */
static void submit_angles(const float angles[6])
{
    float heights[6];
    for (int i = 0; i < 6; i++) {
        heights[i] = (angles[i] < 0) ? -1.0f : (float)height_from_angle(angles[i]);
    }
    execute_gateway_commands(
        GATEWAY_TS_INTERNAL,   /* internal submission: bypass the epoch-ms replay guard */
        heights[0], heights[1], heights[2],
        heights[3], heights[4], heights[5],
        999.0f   /* Trusted pre-defined sequence; skip adjacent-diff safety check */
    );
}


/**
 * @brief Initialise the motor-command module; all state reset to idle.
 */
void motor_cmd_init(void)
{
    s_mode         = CMD_IDLE;
    s_return_step  = 0;
    s_return_cycle = 0;
    s_preset_index = 0;
    s_hold_timer   = 0;
    s_done         = false;
}

/**
 * @brief Start the ball-return multi-step sequence.
 *
 * Begins at step 1, cycle 1 and submits the first angle set immediately.
 */
void motor_cmd_start_return(void)
{
    ESP_LOGI(TAG, "[MODE_FSM] Ball-return started");
    s_mode         = CMD_RETURN;
    s_return_step  = 0;
    s_return_cycle = 0;
    s_hold_timer   = 0;
    s_done         = false;

    submit_angles(RETURN_STEPS[0].angles);
    ESP_LOGI(TAG, "  step 1/%d, cycle 1/%d", RETURN_STEP_COUNT, RETURN_CYCLE_MIN);
}

/**
 * @brief Start the random-terrain mode.
 *
 * Picks a random preset from the terrain table and submits its angles
 * immediately.
 */
void motor_cmd_start_random(void)
{
    ESP_LOGI(TAG, "[MODE_FSM] Random-terrain started");
    s_mode         = CMD_RANDOM;
    s_hold_timer   = 0;
    s_done         = false;

    s_preset_index = (uint8_t)(esp_random() % TERRAIN_PRESET_COUNT);
    submit_angles(TERRAIN_PRESETS[s_preset_index].angles);
    ESP_LOGI(TAG, "  preset %d/%d", s_preset_index + 1, TERRAIN_PRESET_COUNT);
}

/**
 * @brief Immediately stop all motors (ESTOP over CAN) and reset to idle.
 */
void motor_cmd_stop(void)
{
    ESP_LOGI(TAG, "[MODE_FSM] Stopped");
    gateway_estop();
    s_mode         = CMD_IDLE;
    s_return_step  = 0;
    s_return_cycle = 0;
    s_preset_index = 0;
    s_hold_timer   = 0;
    s_done         = false;
}

/**
 * @brief Advance the step sequencer and hold timers.
 *
 * Must be called every CONTROL_LOOP_MS from the main loop.
 *
 * @param dt_ms Elapsed milliseconds since the last tick.
 */
void motor_cmd_tick(uint32_t dt_ms)
{
    if (s_mode == CMD_IDLE) return;

    /* Wait until all motors in the current batch have arrived. */
    if (!gateway_is_queue_idle()) return;

    /* Hold after arrival. */
    s_hold_timer += dt_ms;

    if (s_mode == CMD_RETURN) {
        uint32_t hold = RETURN_STEPS[s_return_step].hold_ms;
        if (s_hold_timer < hold) return;

        /* Advance to the next step. */
        s_hold_timer = 0;
        s_return_step++;

        if (s_return_step >= RETURN_STEP_COUNT) {
            s_return_cycle++;
            ESP_LOGI(TAG, "  cycle %d/%d complete",
                     s_return_cycle, RETURN_CYCLE_MIN);

            if (s_return_cycle >= RETURN_CYCLE_MIN) {
                ESP_LOGI(TAG, "Ball-return finished - %d cycles", s_return_cycle);
                s_done = true;
                s_mode = CMD_IDLE;
                return;
            }
            s_return_step = 0;
        }

        submit_angles(RETURN_STEPS[s_return_step].angles);
        ESP_LOGI(TAG, "  step %d/%d, cycle %d/%d",
                 s_return_step + 1, RETURN_STEP_COUNT,
                 s_return_cycle + 1, RETURN_CYCLE_MIN);

    } else /* CMD_RANDOM */ {
        /* Random terrain: one-shot — done once all motors arrive. */
        ESP_LOGI(TAG, "Random-terrain finished - preset %d/%d",
                 s_preset_index + 1, TERRAIN_PRESET_COUNT);
        s_done = true;
        s_mode = CMD_IDLE;
    }
}

/**
 * @brief Report whether a motor sequence is currently in progress.
 *
 * @return true if motors are still moving or holding; false if idle.
 */
bool motor_cmd_is_running(void)
{
    return s_mode != CMD_IDLE;
}

/**
 * @brief One-shot completion flag.
 *
 * Returns true exactly once when a full sequence finishes normally, then
 * auto-clears so a stale flag cannot re-trigger the completion path.
 *
 * @return true exactly once per completed sequence.
 */
bool motor_cmd_is_done(void)
{
    bool was_done = s_done;
    s_done = false;
    return was_done;
}

/**
 * @brief Return the FSM mode that is currently driving the motor command.
 *
 * Used by lower layers (gateway) to determine which FSM mode to flag as
 * ERROR when a hardware fault (stall, timeout, sensor fault) is detected.
 *
 * @return The active fsm_mode_t, or FSM_MODE_COUNT if no command is running.
 */
fsm_mode_t motor_cmd_active_fsm_mode(void)
{
    switch (s_mode) {
        case CMD_RETURN: return FSM_MODE_RETURN;
        case CMD_RANDOM: return FSM_MODE_RANDOM;
        default:         return FSM_MODE_COUNT;
    }
}
