#include "gateway.h"
#include "app_config.h"
#include "board_config.h"
#include "config_mgr.h"
#include "height_map.h"
#include "indicator.h"
#include "hal_can.h"
#include "hal_system.h"
#include "ble_message.h"
#include "ota.h"
#include "enum_manager.h"
#include "esp_app_desc.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>

#ifndef MOTOR_TOTAL_COUNT
#define MOTOR_TOTAL_COUNT 6
#endif

#ifndef MOTOR_STATUS_STANDBY
#define MOTOR_STATUS_STANDBY 0u
#endif
#ifndef MOTOR_STATUS_RUNNING
#define MOTOR_STATUS_RUNNING 1u
#endif
#ifndef MOTOR_STATUS_ARRIVED
#define MOTOR_STATUS_ARRIVED 2u
#endif
#ifndef MOTOR_STATUS_STALLED
#define MOTOR_STATUS_STALLED 3u
#endif

#ifndef MOTOR_DEFAULT_MAX_SPEED
#define MOTOR_DEFAULT_MAX_SPEED 1000
#endif

#ifndef ANGLE_CALIB_MIN_DEG
#define ANGLE_CALIB_MIN_DEG 0.0f
#endif
#ifndef ANGLE_CALIB_MAX_DEG
#define ANGLE_CALIB_MAX_DEG 360.0f
#endif

#ifndef CAN_CONFIG_CMD_CALIBRATE
#define CAN_CONFIG_CMD_CALIBRATE 0xA5
#endif
#ifndef CAN_EVENT_CMD_CALIBRATION_LIMIT
#define CAN_EVENT_CMD_CALIBRATION_LIMIT 0xA7
#endif
#ifndef CAN_EVENT_CMD_CALIBRATION_RESULT
#define CAN_EVENT_CMD_CALIBRATION_RESULT 0xA6
#endif
#ifndef CAN_EVENT_CMD_APP_VERSION
#define CAN_EVENT_CMD_APP_VERSION 0xA8
#endif
#ifndef CAN_CONFIG_CMD_REPORT_VERSION
#define CAN_CONFIG_CMD_REPORT_VERSION 0xB3
#endif

/** @brief Timestamp of the most recent valid motion command, used to reject expired or out-of-order commands. */
static long long last_valid_timestamp = 0;

/** @brief Motor task queue item structure. */
typedef struct {
    uint8_t motor_id;      /**< Motor ID (1-6). */
    float target_angle;    /**< Target angle. */
    int16_t max_speed;     /**< Maximum speed. */
    bool valid;            /**< Whether this task is valid. */
    uint8_t retries;       /**< Re-dispatch attempts used (stall recovery / failed CAN send). */
} motor_task_t;

/** @brief Motor task queue, up to MOTOR_TOTAL_COUNT motors. */
static motor_task_t motor_queue[MOTOR_TOTAL_COUNT];

/** @brief Index of the motor currently executing; -1 means no motor is running. */
static int8_t current_motor_index = -1;

/** @brief Current motor status tracking, used to determine whether a motor has arrived. */
static uint8_t motor_status[MOTOR_TOTAL_COUNT];

/** @brief Motor sensor error flags; true means that motor's sensor is faulty. */
static bool motor_sensor_error[MOTOR_TOTAL_COUNT];


/** @brief Timeout counter (milliseconds) while waiting for a motor to arrive. */
static uint32_t motor_wait_timeout = 0;

/** @brief Motor start delay counter (milliseconds), used for the start interval between adjacent motors. */
static uint32_t motor_start_delay_counter = 0;

/** @brief Queue completion flag, prevents emitting the queue_complete message more than once. */
static bool queue_completed = false;

/** @brief Maximum wait time per motor (milliseconds); exceeding it skips the motor. */
#define MOTOR_WAIT_TIMEOUT_MS 10000

/** @brief Settle time (milliseconds) after dispatching a motor before a STALLED
 * status is honored. A node that stalled on the PREVIOUS command keeps reporting
 * ERROR in its periodic feedback until it processes the new command; one such
 * stale frame arriving just after dispatch must not skip the brand-new task.
 * The slave cannot genuinely re-stall before ~800 ms (300 ms recovery grace +
 * 500 ms trip window), so 200 ms only filters stale reports. */
#define MOTOR_STALL_SETTLE_MS 200

/** @brief Maximum automatic re-dispatches of one queued task. A slave that
 * trips its stall detector while breaking static friction from rest recovers
 * when it receives a fresh motion command (the command re-arms its detector
 * and restarts the motor with friction already broken), so the gateway
 * re-issues the command instead of skipping the motor. Also bounds the quick
 * retry when the dispatch CAN frame itself fails to send. */
#define MOTOR_DISPATCH_RETRY_MAX 2

typedef struct {
    float forward_raw;
    float reverse_raw;
    bool  has_forward;
    bool  has_reverse;
} calib_progress_t;

static calib_progress_t s_calib_progress[MOTOR_TOTAL_COUNT];
/* Shared between the BLE/UART task (which triggers calibration) and the main
 * loop task (which runs the enum tick and the calibration state machine), so
 * these must be volatile for cross-task visibility. */
static volatile bool  s_calibration_active = false;
static volatile bool  s_calibration_pending = false;
static volatile uint32_t s_calibration_started_ms = 0;
static volatile uint8_t s_calibration_finished_mask = 0;

#define CALIBRATION_START_GRACE_MS 50U
#define CALIBRATION_TIMEOUT_MS 30000U

#define POST_OTA_REENUM_TIMEOUT_MS 8000U
#define POST_OTA_CONFIG_REPEATS 3U
#define POST_OTA_CONFIG_GAP_MS 75U
#define POST_OTA_VERSION_WAIT_MS 2000U
#define POST_OTA_VERSION_ATTEMPTS 2U

typedef enum {
    POST_OTA_IDLE = 0,
    POST_OTA_WAIT_REENUM,
    POST_OTA_SEND_CONFIG,
    POST_OTA_WAIT_VERSION
} post_ota_phase_t;

typedef struct {
    volatile post_ota_phase_t phase;
    volatile uint8_t expected_mask;
    volatile uint8_t reenum_seen_mask;
    volatile uint8_t version_seen_mask;
    uint8_t version_expected_mask;
    uint8_t config_repeats;
    uint8_t version_attempts;
    bool send_failed;
    uint32_t deadline_ms;
    const char *region;
} post_ota_state_t;

static post_ota_state_t s_post_ota;

static bool gateway_can_send_checked(uint32_t id, const uint8_t *data, uint8_t len,
                                     uint32_t timeout_ms, const char *context);
static void gateway_clear_calib_progress(uint8_t motor_id);
static float gateway_unpack_angle_x100(const uint8_t *bytes);
static float gateway_unpack_u16_x100(const uint8_t *bytes);
static void gateway_emit_calibration_limit(uint8_t motor_id, const char *direction,
                                           float raw_angle, uint16_t raw_count);
static void gateway_emit_calibration_started_all(void);
static void gateway_emit_calibrated(uint8_t motor_id, float reverse_raw, float forward_raw, float raw_span);
static void handle_estop(void);
static void handle_apm_version_query(const char *line);

static bool gateway_post_ota_send_version_query(void)
{
    uint8_t data[8] = {0};
    data[0] = 0x02;
    data[1] = 0x00;
    data[4] = CAN_CONFIG_CMD_REPORT_VERSION;
    return gateway_can_send_checked(MASTER_CAN_ID, data, 8, 20, "post_ota_version_query");
}

static void gateway_post_ota_finish(void)
{
    uint8_t expected = s_post_ota.expected_mask;
    uint8_t reenum_seen = s_post_ota.reenum_seen_mask & expected;
    uint8_t missing = expected & (uint8_t)~reenum_seen;
    uint8_t version_seen = s_post_ota.version_seen_mask & s_post_ota.version_expected_mask;
    uint8_t version_missing = s_post_ota.version_expected_mask & (uint8_t)~version_seen;
    bool ok = !s_post_ota.send_failed && missing == 0u && version_missing == 0u;

    ble_message_send_fmt("{\"motor\":\"DC\",\"ota_post_sync\":\"%s\","
                         "\"region\":\"%s\",\"expected\":%u,\"reenum_seen\":%u,"
                         "\"missing\":%u,\"config_repeats\":%u,"
                         "\"version_seen\":%u,\"version_missing\":%u}\n",
                         ok ? "done" : "error", s_post_ota.region,
                         (unsigned)expected, (unsigned)reenum_seen, (unsigned)missing,
                         (unsigned)s_post_ota.config_repeats, (unsigned)version_seen,
                         (unsigned)version_missing);
    s_post_ota.phase = POST_OTA_IDLE;
}

void gateway_post_ota_schedule(uint8_t expected_mask, const char *region)
{
    s_post_ota.expected_mask = expected_mask;
    s_post_ota.reenum_seen_mask = 0;
    s_post_ota.version_seen_mask = 0;
    s_post_ota.version_expected_mask = 0;
    s_post_ota.config_repeats = 0;
    s_post_ota.version_attempts = 0;
    s_post_ota.send_failed = false;
    s_post_ota.region = region;
    s_post_ota.deadline_ms = hal_system_get_tick_ms() + POST_OTA_REENUM_TIMEOUT_MS;
    s_post_ota.phase = POST_OTA_WAIT_REENUM;
}

void gateway_post_ota_tick(void)
{
    uint32_t now = hal_system_get_tick_ms();

    if (s_post_ota.phase == POST_OTA_WAIT_REENUM) {
        if ((s_post_ota.reenum_seen_mask & s_post_ota.expected_mask) == s_post_ota.expected_mask ||
            (int32_t)(now - s_post_ota.deadline_ms) >= 0) {
            s_post_ota.phase = POST_OTA_SEND_CONFIG;
            s_post_ota.deadline_ms = now;
        }
    }

    if (s_post_ota.phase == POST_OTA_SEND_CONFIG &&
        (int32_t)(now - s_post_ota.deadline_ms) >= 0) {
        system_config_t *cfg = config_mgr_get();
        uint8_t data[8] = {0x02, 0x00, (uint8_t)(cfg->min_pwm >> 8),
                           (uint8_t)cfg->min_pwm, 0, 0,
                           (uint8_t)cfg->timeout_s, (uint8_t)cfg->report_s};
        if (!gateway_can_send_checked(MASTER_CAN_ID, data, 8, 5, "post_ota_config")) {
            s_post_ota.send_failed = true;
        }
        s_post_ota.config_repeats++;
        if (s_post_ota.config_repeats < POST_OTA_CONFIG_REPEATS) {
            s_post_ota.deadline_ms = now + POST_OTA_CONFIG_GAP_MS;
        } else {
            s_post_ota.version_expected_mask =
                s_post_ota.expected_mask & s_post_ota.reenum_seen_mask;
            s_post_ota.version_seen_mask = 0;
            s_post_ota.version_attempts = 1;
            if (!gateway_post_ota_send_version_query()) {
                s_post_ota.send_failed = true;
            }
            s_post_ota.deadline_ms = now + POST_OTA_VERSION_WAIT_MS;
            s_post_ota.phase = POST_OTA_WAIT_VERSION;
        }
    }

    if (s_post_ota.phase == POST_OTA_WAIT_VERSION) {
        if ((s_post_ota.version_seen_mask & s_post_ota.version_expected_mask) ==
            s_post_ota.version_expected_mask) {
            gateway_post_ota_finish();
        } else if ((int32_t)(now - s_post_ota.deadline_ms) >= 0) {
            if (s_post_ota.version_attempts < POST_OTA_VERSION_ATTEMPTS) {
                s_post_ota.version_attempts++;
                if (!gateway_post_ota_send_version_query()) {
                    s_post_ota.send_failed = true;
                }
                s_post_ota.deadline_ms = now + POST_OTA_VERSION_WAIT_MS;
            } else {
                gateway_post_ota_finish();
            }
        }
    }
}

static float gateway_unpack_u16_x100(const uint8_t *bytes)
{
    uint16_t value = (uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8);
    return (float)value / 100.0f;
}

static void gateway_emit_calibration_started_all(void)
{
    ble_message_send("{\"motor\":\"DC\", \"status\":\"calibration_started\", "
                     "\"msg\":\"Calibration started for all nodes\"}\n");
}

static void gateway_process_pending_calibration(void)
{
    uint32_t now_ms = hal_system_get_tick_ms();

    if (s_calibration_pending &&
        (now_ms - s_calibration_started_ms) >= CALIBRATION_START_GRACE_MS) {
        s_calibration_pending = false;
        s_calibration_active = true;
    }

    if ((s_calibration_pending || s_calibration_active) &&
        (now_ms - s_calibration_started_ms) >= CALIBRATION_TIMEOUT_MS) {
        s_calibration_pending = false;
        s_calibration_active = false;
        ble_message_send("{\"motor\":\"DC\", \"status\":\"calibration_timeout\", "
                         "\"msg\":\"Calibration timed out\"}\n");
    }
}

static void gateway_request_calibration_broadcast(void)
{
    if (s_calibration_active || s_calibration_pending) {
        return;
    }

    /* Quiesce the node-id enumeration BEFORE touching the bus. This runs in the
     * BLE/UART task while enum_manager_tick() runs in the main-loop task; until
     * this hold-off flag is set the main loop keeps firing enum POLL/OFFER/
     * ASSIGN frames. Left running, that enum traffic — especially the ASSIGN
     * burst relocating the last-to-converge node — piles into the slaves' 3-deep
     * RX FIFO at the same instant as the ESTOP + CALIBRATE burst below, and the
     * busiest node (the one still being relocated, i.e. the highest id / lowest
     * CAN priority) drops the single un-retried CALIBRATE frame and never
     * calibrates. Setting the hold-off first makes enum go silent immediately;
     * the delay below then drains any already-in-flight enum frames. */
    s_calibration_started_ms = hal_system_get_tick_ms();
    s_calibration_finished_mask = 0;
    s_calibration_pending = true;

    handle_estop();
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        gateway_clear_calib_progress((uint8_t)(i + 1));
    }
    gateway_emit_calibration_started_all();

    /* Give the slaves a beat between the ESTOP and the CALIBRATE broadcast:
     * their bxCAN RX FIFO is only 3 frames deep and is drained from a 10 ms
     * control loop, and the ESTOP triggers an immediate feedback frame from
     * every node. Sending the CALIBRATE back-to-back risks it being dropped
     * on FIFO overflow, leaving some boards uncalibrated. With enum already
     * quiesced above, this also lets the slaves drain any leftover enum frames
     * before the CALIBRATE lands. */
    hal_delay_ms(30);

    uint8_t data[8] = {0};
    data[0] = 0x02;
    data[1] = 0x00;
    data[4] = CAN_CONFIG_CMD_CALIBRATE;
    if (gateway_can_send_checked(MASTER_CAN_ID, data, 8, 20, "calibration_broadcast")) {
        /* Re-stamp from the actual broadcast so the grace/timeout windows in
         * gateway_process_pending_calibration() measure from when calibration
         * really started, not from when enum was quiesced above. */
        s_calibration_started_ms = hal_system_get_tick_ms();
    } else {
        s_calibration_pending = false;
        s_calibration_active = false;
    }
}

static void gateway_clear_calib_progress(uint8_t motor_id)
{
    if (motor_id < 1 || motor_id > MOTOR_TOTAL_COUNT) {
        return;
    }
    calib_progress_t *p = &s_calib_progress[motor_id - 1];
    p->forward_raw = 0.0f;
    p->reverse_raw = 0.0f;
    p->has_forward = false;
    p->has_reverse = false;
}

static float gateway_unpack_angle_x100(const uint8_t *bytes)
{
    int32_t value = (int32_t)((uint32_t)bytes[0] |
                              ((uint32_t)bytes[1] << 8) |
                              ((uint32_t)bytes[2] << 16) |
                              ((uint32_t)bytes[3] << 24));
    return (float)value / 100.0f;
}

static float gateway_signed_raw_span(float raw_from, float raw_to)
{
    float delta = raw_to - raw_from;
    while (delta > 180.0f) {
        delta -= 360.0f;
    }
    while (delta < -180.0f) {
        delta += 360.0f;
    }
    return fabsf(delta);
}

static void gateway_emit_calibration_limit(uint8_t motor_id, const char *direction,
                                           float raw_angle, uint16_t raw_count)
{
    ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%u, \"status\":\"calibration_limit\", "
                         "\"direction\":\"%s\", \"raw_angle\":%.2f, \"raw_count\":%u}\n",
                         motor_id, direction, raw_angle, (unsigned)raw_count);
}

static void gateway_emit_calibrated(uint8_t motor_id, float reverse_raw, float forward_raw, float raw_span)
{
    ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%u, \"status\":\"calibrated\", "
                         "\"msg\":\"Calibration succeeded\", "
                         "\"reverse_raw\":%.2f, \"forward_raw\":%.2f, \"raw_span\":%.2f}\n",
                         motor_id, reverse_raw, forward_raw, raw_span);
}


/**
 * @brief Send a CAN frame and, on failure, report via JSON over the serial port to avoid silent bus problems.
 *
 * @param id CAN frame ID.
 * @param data CAN data buffer.
 * @param len CAN data length.
 * @param timeout_ms Send wait timeout, in milliseconds.
 * @param context Description of the current send action, used for fault localization.
 * @return true on send success; false on send failure.
 */
static bool gateway_can_send_checked(uint32_t id, const uint8_t *data, uint8_t len,
                                     uint32_t timeout_ms, const char *context)
{
    if (hal_can_send(id, data, len, timeout_ms))
        return true;

    char error_msg[128];
    snprintf(error_msg, sizeof(error_msg),
             "{\"motor\":\"DC\", \"status\":\"error\", "
             "\"msg\":\"CAN transmit failed: %s, id=0x%03lx\"}\n",
             context, (unsigned long)id);
    
    // Send the error message over UART and BLE simultaneously.
    ble_message_send(error_msg);
    
    return false;
}

/**
 * @brief Initialize the gateway module internal state.
 *
 * @param None.
 * @return None.
 */
void gateway_init(void)
{
    memset(&s_post_ota, 0, sizeof(s_post_ota));
    last_valid_timestamp = 0;
    current_motor_index = -1;
    motor_wait_timeout = 0;
    motor_start_delay_counter = 0;
    queue_completed = false;
    // Initialize the motor queue and status.
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        motor_queue[i].valid = false;
        motor_status[i] = 0; // 0=standby
        motor_sensor_error[i] = false;
    }
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        gateway_clear_calib_progress((uint8_t)(i + 1));
    }
    enum_manager_init();
}

/**
 * @brief Broadcast the current system configuration to all slave nodes over CAN.
 *
 * @param None.
 * @return None.
 */
void gateway_broadcast_config(void)
{
    /** Pointer to the current system configuration, used to populate the broadcast config frame. */
    system_config_t *cfg = config_mgr_get();

    /** CAN config broadcast data frame, containing the command code, minimum PWM, timeout and report period. */
    uint8_t data[8] = {0};

    data[0] = 0x02;
    data[1] = 0x00;
    data[2] = (cfg->min_pwm >> 8) & 0xFF;
    data[3] = cfg->min_pwm & 0xFF;
    data[4] = 0;
    data[5] = 0;
    data[6] = (uint8_t)cfg->timeout_s;
    data[7] = (uint8_t)cfg->report_s;

    gateway_can_send_checked(MASTER_CAN_ID, data, 8, 5, "broadcast_or_command");
}

/**
 * @brief Check the CAN controller health and attempt recovery when stopped or bus-off.
 *
 * @param None.
 * @return None.
 */
 void gateway_can_health_check(void)
 {
     static uint32_t recovery_start_ms = 0;
     static bool recovering = false;
     
     hal_can_state_t state = hal_can_get_state();
     
     char error_msg[128];
     if (state == HAL_CAN_STATE_BUS_OFF) {
         if (!recovering) {
             snprintf(error_msg, sizeof(error_msg),
                      "{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"CAN bus-off, recovering\"}\n");
             ble_message_send(error_msg);
             hal_can_recover();
             recovery_start_ms = hal_system_get_tick_ms();
             recovering = true;
         }
     } else if (state == HAL_CAN_STATE_STOPPED) {
         if (recovering && (hal_system_get_tick_ms() - recovery_start_ms) >= 50) {
             snprintf(error_msg, sizeof(error_msg),
                      "{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"CAN stopped, restarting\"}\n");
             ble_message_send(error_msg);
             hal_can_restart();
             recovering = false;
         } else if (!recovering) {
             snprintf(error_msg, sizeof(error_msg),
                      "{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"CAN stopped, restarting\"}\n");
             ble_message_send(error_msg);
             hal_can_restart();
         }
     } else if (state == HAL_CAN_STATE_RUNNING) {
         recovering = false;
         uint8_t tec, rec;
         if (hal_can_get_error_counters(&tec, &rec)) {
             if (tec > 96 || rec > 96) {
                 /* The health check runs every CONTROL_LOOP_MS (10 ms). Without
                  * rate limiting a stuck bus (no ACK -> TEC pinned high) would
                  * emit this warning ~100x/s and flood the BLE/UART link,
                  * drowning out every other message. Emit at most once every
                  * CAN_WARN_INTERVAL_MS. */
                 static uint32_t last_warn_ms = 0;
                 const uint32_t CAN_WARN_INTERVAL_MS = 2000U;
                 uint32_t now_ms = hal_system_get_tick_ms();
                 if (last_warn_ms == 0 || (now_ms - last_warn_ms) >= CAN_WARN_INTERVAL_MS) {
                     last_warn_ms = now_ms;
                     snprintf(error_msg, sizeof(error_msg),
                              "{\"motor\":\"DC\", \"status\":\"warning\", \"msg\":\"CAN error: TEC=%d, REC=%d\"}\n",
                              tec, rec);
                     ble_message_send(error_msg);
                 }
             }
         }
     }
 }

/**
 * @brief Poll and process all feedback frames received on the CAN bus.
 *
 * @param None.
 * @return None.
 */
void gateway_can_rx_handler(void)
{
    gateway_process_pending_calibration();

    /* Drive the master-driven node-id enumeration (POLL/OFFER/ASSIGN cycle).
     * Held off while a calibration is in flight so POLL/OFFER frames and the
     * slaves' ENUM_ACK replies don't compete with the calibration traffic on
     * the slaves' shallow RX FIFOs. */
    if (!s_calibration_active && !s_calibration_pending) {
        enum_manager_tick(hal_system_get_tick_ms());
    }

    /** Received CAN frame ID. */
    uint32_t id;

    /** Received CAN data and data length. */
    uint8_t  data[8], len;

    while (hal_can_receive(&id, data, &len, 0)) {
        /* ENUM_ACK(id, uid, wait_tick) from a slave answering POLL/OFFER/ASSIGN.
         * data[0]=id, data[1..4]=uid LE32, data[5..7]=wait_tick LE24 (ms). */
        if (id == CAN_STD_ID_ENUM_ACK && len >= 5) {
            uint32_t uid = (uint32_t)data[1] | ((uint32_t)data[2] << 8) |
                           ((uint32_t)data[3] << 16) | ((uint32_t)data[4] << 24);
            uint32_t wait_tick = 0;
            if (len >= 8) {
                wait_tick = (uint32_t)data[5] | ((uint32_t)data[6] << 8) |
                            ((uint32_t)data[7] << 16);
            }
            enum_manager_on_ack(data[0], uid, wait_tick);
            if (s_post_ota.phase == POST_OTA_WAIT_REENUM &&
                data[0] >= 1 && data[0] <= MOTOR_TOTAL_COUNT) {
                s_post_ota.reenum_seen_mask |= (uint8_t)(1u << (data[0] - 1u));
            }
            continue;
        }

        if (id == MASTER_CAN_ID && len >= 5 && data[0] == 0x02 &&
            data[4] == CAN_CONFIG_CMD_CALIBRATE) {
            if (!s_calibration_active && !s_calibration_pending) {
                gateway_emit_calibration_started_all();
                for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
                    gateway_clear_calib_progress((uint8_t)(i + 1));
                }
                s_calibration_pending = true;
            }
            continue;
        }

        if (id >= (CAN_MOTOR_ID_BASE + 1) && id <= (CAN_MOTOR_ID_BASE + MOTOR_TOTAL_COUNT)) {
            uint8_t motor_id = (uint8_t)(id - CAN_MOTOR_ID_BASE);
            if (len >= 4 && data[0] == CAN_EVENT_CMD_APP_VERSION) {
                if (s_post_ota.phase == POST_OTA_WAIT_VERSION) {
                    s_post_ota.version_seen_mask |= (uint8_t)(1u << (motor_id - 1u));
                }
                uint8_t with_bootloader = (len >= 5) ? data[4] : 0;
                uint8_t test_build = (len >= 6) ? data[5] : 0;
                ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%u, "
                                     "\"status\":\"apm_version\", "
                                     "\"fw\":\"%u.%u.%u\", "
                                     "\"major\":%u, \"minor\":%u, \"patch\":%u, "
                                     "\"with_bootloader\":%u, \"test_build\":%u}\n",
                                     motor_id,
                                     (unsigned)data[1], (unsigned)data[2], (unsigned)data[3],
                                     (unsigned)data[1], (unsigned)data[2], (unsigned)data[3],
                                     (unsigned)with_bootloader, (unsigned)test_build);
                continue;
            }
            if (len >= 6 && data[0] == CAN_EVENT_CMD_CALIBRATION_LIMIT) {
                float raw_angle = gateway_unpack_angle_x100(&data[2]);
                uint16_t raw_count = 0;
                if (len >= 8) {
                    raw_count = (uint16_t)data[6] | ((uint16_t)data[7] << 8);
                }
                if (motor_id >= 1 && motor_id <= MOTOR_TOTAL_COUNT) {
                    calib_progress_t *p = &s_calib_progress[motor_id - 1];
                    if (data[1] == 0) {
                        p->forward_raw = raw_angle;
                        p->has_forward = true;
                        gateway_emit_calibration_limit(motor_id, "forward", raw_angle, raw_count);
                    } else if (data[1] == 1) {
                        p->reverse_raw = raw_angle;
                        p->has_reverse = true;
                        gateway_emit_calibration_limit(motor_id, "reverse", raw_angle, raw_count);
                    }
                }
                continue;
            }
            if (len >= 2 && data[0] == CAN_EVENT_CMD_CALIBRATION_RESULT) {
                bool ok = data[1] != 0;
                if (ok) {
                    float reverse_raw = 0.0f;
                    float forward_raw = 0.0f;
                    float raw_span = 0.0f;
                    bool has_detail = (len >= 8) &&
                        ((data[2] | data[3] | data[4] | data[5] | data[6] | data[7]) != 0);
                    calib_progress_t *p = NULL;
                    if (motor_id >= 1 && motor_id <= MOTOR_TOTAL_COUNT) {
                        p = &s_calib_progress[motor_id - 1];
                    }
                    if (has_detail) {
                        reverse_raw = gateway_unpack_u16_x100(&data[2]);
                        forward_raw = gateway_unpack_u16_x100(&data[4]);
                        raw_span = gateway_unpack_u16_x100(&data[6]);
                        if (raw_span <= 0.0f) {
                            raw_span = gateway_signed_raw_span(reverse_raw, forward_raw);
                        }
                        if (p != NULL) {
                            if (!p->has_forward) {
                                gateway_emit_calibration_limit(motor_id, "forward", forward_raw, 0);
                            }
                            if (!p->has_reverse) {
                                gateway_emit_calibration_limit(motor_id, "reverse", reverse_raw, 0);
                            }
                        }
                        gateway_emit_calibrated(motor_id, reverse_raw, forward_raw, raw_span);
                        gateway_clear_calib_progress(motor_id);
                    } else {
                        if (p != NULL && p->has_forward && p->has_reverse) {
                            raw_span = gateway_signed_raw_span(p->reverse_raw, p->forward_raw);
                            gateway_emit_calibrated(motor_id, p->reverse_raw, p->forward_raw, raw_span);
                            gateway_clear_calib_progress(motor_id);
                        } else {
                            gateway_emit_calibrated(motor_id, 0.0f, 0.0f, 0.0f);
                        }
                    }
                    motor_status[motor_id - 1] = MOTOR_STATUS_STANDBY;
                } else {
                    ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%u, \"status\":\"calibration_failed\", \"msg\":\"Calibration failed\"}\n",
                                         motor_id);
                    motor_status[motor_id - 1] = MOTOR_STATUS_STALLED;
                    gateway_clear_calib_progress(motor_id);
                }
                if (motor_id >= 1 && motor_id <= MOTOR_TOTAL_COUNT) {
                    s_calibration_finished_mask |= (uint8_t)(1U << (motor_id - 1U));
                    /* Complete when every ENUMERATED board has reported — not a
                     * hard-coded all-6 mask, so partial racks (any number of
                     * boards on the bus) finish cleanly instead of riding the
                     * 30 s timeout. */
                    uint8_t present = enum_manager_present_mask();
                    if (present != 0 &&
                        (s_calibration_finished_mask & present) == present) {
                        s_calibration_pending = false;
                        s_calibration_active = false;
                        ble_message_send("{\"motor\":\"DC\", \"status\":\"calibration_complete\", "
                                         "\"msg\":\"All calibration reports received\"}\n");
                    }
                }
            }
            continue;
        }

        if (id >= 0x01 && id <= 0x06) {
            if (len < 6) {
                ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"error\", "
                                 "\"msg\":\"Invalid short CAN feedback frame from id=0x%03lx\"}\n",
                                 (unsigned long)id);
                continue;
            }

            /** Node status parsed from the high 3 bits of protocol byte 0. */
            uint8_t rx_status = data[0] >> 5;

            /** Raw node position value, 0~65535 mapped to 0~360 degrees. */
            uint16_t pos_raw  = (data[2] << 8) | data[3];

            /** Current node angle, in degrees. */
            float current_angle = ANGLE_CALIB_MIN_DEG +
                                  (pos_raw / 65535.0f) * (ANGLE_CALIB_MAX_DEG - ANGLE_CALIB_MIN_DEG);
            int current_height = height_from_angle(current_angle);

            /** Node status string, used for serial JSON status reporting. */
            const char *status_str = "running";
            bool is_sensor_error = false;

            if (rx_status == 2)      status_str = "arrived";
            else if (rx_status == 0) status_str = "standby";
            else if (rx_status == 3) status_str = "error";
            else if (rx_status == 4) {
                status_str = "sensor_error";
                is_sensor_error = true;
            }

            // Update motor status tracking.
            if (id >= 1 && id <= MOTOR_TOTAL_COUNT) {
                motor_status[id - 1] = rx_status;

                // Update the sensor error flag.
                if (is_sensor_error && !motor_sensor_error[id - 1]) {
                    motor_sensor_error[id - 1] = true;
                    ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"sensor_error\", "
                                    "\"msg\":\"Motor %lu encoder read failed\", \"height\":%d}\n",
                                    (unsigned long)id, (unsigned long)id, current_height);
                } else if (!is_sensor_error && motor_sensor_error[id - 1]) {
                    motor_sensor_error[id - 1] = false;
                    ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"sensor_recovered\", "
                                    "\"msg\":\"Motor %lu encoder recovered\", \"height\":%d}\n",
                                    (unsigned long)id, (unsigned long)id, current_height);
                } else if (!is_sensor_error) {
                    ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"%s\", \"height\":%d}\n",
                                    (unsigned long)id, status_str, current_height);
                }
            } else {
                ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%lu, \"status\":\"%s\", \"height\":%d}\n",
                                (unsigned long)id, status_str, current_height);
            }

            indicator_set(0, 100, 0, 3);
        }
    }
}

/**
 * @brief Send the local motor status feedback CAN frame.
 *
 * @param base_mode Base mode field, occupying the low 2 bits of the protocol.
 * @param status_code Status code field, occupying the high 3 bits of the protocol.
 * @return None.
 */

/**
 * @brief Start the next motor task in the queue.
 *
 * @param None.
 * @return None.
 */
static void start_next_motor(void)
{
    // Check whether a delay is required.
    if (motor_start_delay_counter > 0) {
        motor_start_delay_counter -= CONTROL_LOOP_MS;
        if (motor_start_delay_counter > CONTROL_LOOP_MS) {
            return;
        }
        motor_start_delay_counter = 0;
    }
    // Find the next valid task.
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        if (motor_queue[i].valid) {
            current_motor_index = i;
            motor_wait_timeout = 0;
            
            uint8_t motor_id = motor_queue[i].motor_id;
            float angle = motor_queue[i].target_angle;
            int16_t speed = motor_queue[i].max_speed;
            
            ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_start\", \"id\":%d, \"target\":%.2f}\n",
                            motor_id, angle);
            
            // All motors (including ID 1) are dispatched uniformly over CAN and executed by the slaves.
            uint8_t data[8] = {0};
            data[0] = 0x05;
            data[1] = motor_id;

            uint16_t pos_raw = (uint16_t)(((angle - ANGLE_CALIB_MIN_DEG) /
                                            (ANGLE_CALIB_MAX_DEG - ANGLE_CALIB_MIN_DEG)) * 65535.0f);
            data[2] = (pos_raw >> 8) & 0xFF;
            data[3] = pos_raw & 0xFF;
            data[4] = (speed >> 8) & 0xFF;
            data[5] = speed & 0xFF;

            if (!gateway_can_send_checked(MASTER_CAN_ID, data, 8, 5, "broadcast_or_command")) {
                /* The command never reached the bus, so don't mark the motor
                 * RUNNING and wait out the 10 s arrival timeout: retry on the
                 * next control tick, then skip the task once retries are spent. */
                if (motor_queue[i].retries < MOTOR_DISPATCH_RETRY_MAX) {
                    motor_queue[i].retries++;
                    current_motor_index = -1;
                    return;
                }
                ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_skip\", \"id\":%d, \"msg\":\"CAN dispatch failed\"}\n",
                                motor_id);
                motor_queue[i].valid = false;
                current_motor_index = -1;
                continue;
            }
            motor_status[motor_id - 1] = MOTOR_STATUS_RUNNING;

            return;
        }
    }
    
    // No more tasks.
    current_motor_index = -1;

    // Emit the queue_complete message only the first time.
    if (!queue_completed) {
        queue_completed = true;
        ble_message_send("{\"motor\":\"DC\", \"status\":\"queue_complete\", \"msg\":\"All motors completed\"}\n");
    }
}

/**
 * @brief Update the motor queue scheduler: check the current motor status and start the next motor.
 *
 * @param None.
 * @return None.
 */
void gateway_update_motor_queue(void)
{
    if (current_motor_index == -1) {
        // No task is executing; try to start the next one.
        start_next_motor();
        return;
    }
    // Check whether the current motor has finished.
    uint8_t motor_id = motor_queue[current_motor_index].motor_id;
    uint8_t status = motor_status[motor_id - 1];
    
    if (status == MOTOR_STATUS_ARRIVED) {
        ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_done\", \"id\":%d}\n", motor_id);
        motor_queue[current_motor_index].valid = false;
        current_motor_index = -1;
        
        system_config_t *cfg = config_mgr_get();
        motor_start_delay_counter = cfg->motor_start_delay;
        
        start_next_motor();
    } 
    else if (status == MOTOR_STATUS_STALLED) {
        // Discard STALLED reports inside the settle window: they are stale frames
        // from the previous command's fault, not a verdict on this dispatch.
        // Reset back to RUNNING (the dispatch state) so only a frame received
        // AFTER the window — the slave's verdict on the new command — counts;
        // the slave re-reports its true status every report period anyway.
        motor_wait_timeout += CONTROL_LOOP_MS;
        if (motor_wait_timeout < MOTOR_STALL_SETTLE_MS) {
            motor_status[motor_id - 1] = MOTOR_STATUS_RUNNING;
            return;
        }
        /* A genuine STALLED verdict on this dispatch. Before skipping, re-issue
         * the motion command: it re-arms the slave's stall detector and
         * restarts the motor with static friction already broken — the same
         * recovery a second manual click performs — so a start-from-rest strain
         * or transient jam completes without user intervention. */
        if (motor_queue[current_motor_index].retries < MOTOR_DISPATCH_RETRY_MAX) {
            motor_queue[current_motor_index].retries++;
            ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_retry\", \"id\":%d, \"attempt\":%d, \"msg\":\"Stalled, re-issuing command\"}\n",
                            motor_id, motor_queue[current_motor_index].retries);
            current_motor_index = -1;
            start_next_motor();  /* re-dispatches this same task: it is the first valid one */
            return;
        }
        // Motor stalled; skip this task.
        ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_skip\", \"id\":%d, \"msg\":\"Motor stalled\"}\n", motor_id);
        motor_queue[current_motor_index].valid = false;
        current_motor_index = -1;

        // Set the start delay.
        system_config_t *cfg = config_mgr_get();
        motor_start_delay_counter = cfg->motor_start_delay;

        // Start the next motor.
        start_next_motor();
    }
    else {
        // Motor is running; check for timeout.
        motor_wait_timeout += CONTROL_LOOP_MS;
        if (motor_wait_timeout > MOTOR_WAIT_TIMEOUT_MS) {
            ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_timeout\", \"id\":%d, \"msg\":\"Motor timeout, skipping\"}\n", motor_id);
            motor_queue[current_motor_index].valid = false;
            current_motor_index = -1;

            // Set the start delay.
            system_config_t *cfg = config_mgr_get();
            motor_start_delay_counter = cfg->motor_start_delay;

            // Start the next motor.
            start_next_motor();
        }
    }
}


/**
 * @brief Execute the parsed multi-motor target angle command.
 *
 * @param ts Command timestamp, compared against last_valid_timestamp to prevent old commands from overriding new ones.
 * @param a1 Motor 1 target angle, in degrees; -1 means do not control this motor.
 * @param a2 Motor 2 target angle, in degrees; -1 means do not control this motor.
 * @param a3 Motor 3 target angle, in degrees; -1 means do not control this motor.
 * @param a4 Motor 4 target angle, in degrees; -1 means do not control this motor.
 * @param a5 Motor 5 target angle, in degrees; -1 means do not control this motor.
 * @param a6 Motor 6 target angle, in degrees; -1 means do not control this motor.
 * @param current_limit Maximum adjacent-motor angle difference allowed by this command, in degrees.
 * @return None.
 */
static void execute_gateway_commands(long long ts, float a1, float a2, float a3,
                                     float a4, float a5, float a6, float current_limit)
{
    if (last_valid_timestamp != 0 && ts <= last_valid_timestamp) {
        indicator_set(150, 0, 0, 10);
        ble_message_send("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"Timestamp expired\"}\n");
        return;
    }
    last_valid_timestamp = ts;

    /** Array of target angles for the six motors; indices 0~5 correspond to motor IDs 1~6. */
    /* a1~a6: height 0~254, -1=ignore; adjacent limit compares height values */
    float heights_in[MOTOR_TOTAL_COUNT] = {a1, a2, a3, a4, a5, a6};
    float angles[MOTOR_TOTAL_COUNT];

    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        if (heights_in[i] == -1.0f) {
            angles[i] = -1.0f;
            continue;
        }
        if (heights_in[i] < HEIGHT_CMD_MIN || heights_in[i] > HEIGHT_CMD_MAX) {
            indicator_set(150, 0, 0, 10);
            ble_message_send("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"Height out of range\"}\n");
            return;
        }
        angles[i] = angle_from_height((int)lroundf(heights_in[i]));
    }

    for (int i = 0; i < MOTOR_TOTAL_COUNT - 1; i++) {
        if (heights_in[i] != -1.0f && heights_in[i + 1] != -1.0f) {
            if (fabsf(heights_in[i] - heights_in[i + 1]) > current_limit) {
                indicator_set(150, 0, 0, 10);
                ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"error\", "
                                "\"msg\":\"Adjacent height limit exceeded! Max height diff is %.1f\"}\n",
                                current_limit);
                return;
            }
        }
    }

    indicator_set(0, 0, 150, 5);

    // Clear the existing queue.
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        motor_queue[i].valid = false;
    }
    current_motor_index = -1;
    motor_start_delay_counter = 0;
    queue_completed = false;  // Reset the completion flag.

    // Add all valid motor tasks to the queue.
    int task_count = 0;
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        if (angles[i] != -1.0f) {
            motor_queue[i].motor_id = i + 1;
            motor_queue[i].target_angle = angles[i];
            motor_queue[i].max_speed = MOTOR_DEFAULT_MAX_SPEED;
            motor_queue[i].retries = 0;
            motor_queue[i].valid = true;
            task_count++;
        }
    }

    ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_created\", \"count\":%d, \"msg\":\"Motors will run sequentially\"}\n", 
                    task_count);

    // Start the first motor.
    start_next_motor();
}

/**
 * @brief Handle the emergency-stop command: stop the local motor and broadcast the stop command over CAN.
 *
 * @param None.
 * @return None.
 */
static void handle_estop(void)
{
    // Clear the queue.
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        motor_queue[i].valid = false;
    }
    current_motor_index = -1;
    motor_start_delay_counter = 0;
    queue_completed = false;  // Reset the completion flag.

    /** CAN emergency-stop broadcast frame; command code 0x03 means emergency stop. */
    uint8_t data[8] = {0};
    data[0] = 0x03;
    bool sent = false;
    for (int retry = 0; retry < 3&& !sent; retry++) {
        sent = gateway_can_send_checked(MASTER_CAN_ID, data, 8, 10, "estop_broadcast");
        if (!sent) {
            hal_delay_ms(5);
        }
    }

    if (sent) {
        ble_message_send("{\"motor\":\"DC\", \"status\":\"estop_triggered\"}\n");
    } else {
        ble_message_send("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"ESTOP send failed after 3 retries\"}\n");
    }
}

/**
 * @brief Handle the status query command: report the local status and trigger the slave-node query broadcast.
 *
 * @param None.
 * @return None.
 */
static void handle_calibration(void)
{
    gateway_request_calibration_broadcast();
}

static void handle_single_calibration(int motor_id)
{
    if (motor_id < 1 || motor_id > MOTOR_TOTAL_COUNT) {
        ble_message_send("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"CALIB target out of range\"}\n");
        return;
    }

    gateway_clear_calib_progress((uint8_t)motor_id);

    uint8_t data[8] = {0};
    data[0] = 0x02;  /* CAN_CMD_CONFIG */
    data[1] = (uint8_t)motor_id;
    data[4] = CAN_CONFIG_CMD_CALIBRATE;

    bool ok = gateway_can_send_checked(MASTER_CAN_ID, data, 8, 20, "calibration_single_node");
    ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"calibration_single_sent\", "
                         "\"id\":%d, \"ok\":%s}\n",
                         motor_id, ok ? "true" : "false");
}

static void handle_calibration_command(const char *line)
{
    int target = 0;

    if (sscanf(line, "CALIB,%d", &target) == 1) {
        handle_single_calibration(target);
        return;
    }

    handle_calibration();
}

void gateway_start_calibration(void)
{
    gateway_request_calibration_broadcast();
}

bool gateway_is_calibrating(void)
{
    return s_calibration_active || s_calibration_pending;
}

static void handle_query(void)
{
    /* The gateway itself has no motor/angle sensor, so it only reports its alive status; each slave node reports its angle in its own query response. */
    ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%d, \"status\":\"queried\"}\n",
                    GATEWAY_JSON_ID);

    /** CAN query broadcast frame; currently broadcast to the slave nodes as an empty frame. */
    uint8_t data[8] = {0};
    gateway_can_send_checked(MASTER_CAN_ID, data, 8, 5, "broadcast_or_command");
}

static void handle_apm_version_query(const char *line)
{
    int target = 0;

    if (sscanf(line, "APMVER,%d", &target) != 1) {
        target = 0;
    }
    if (target < 0 || target > MOTOR_TOTAL_COUNT) {
        ble_message_send("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"APMVER target out of range\"}\n");
        return;
    }

    uint8_t data[8] = {0};
    data[0] = 0x02;  /* CAN_CMD_CONFIG */
    data[1] = (uint8_t)target;
    data[4] = CAN_CONFIG_CMD_REPORT_VERSION;

    bool ok = gateway_can_send_checked(MASTER_CAN_ID, data, 8, 20, "apm_version_query");
    uint32_t uid = (target >= 1 && target <= MOTOR_TOTAL_COUNT)
                       ? enum_manager_holder_uid((uint8_t)target)
                       : 0;
    ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"apm_version_query\", "
                         "\"target\":%d, \"present_mask\":%u, \"uid\":\"%08lx\", \"ok\":%s}\n",
                         target, (unsigned)enum_manager_present_mask(),
                         (unsigned long)uid,
                         ok ? "true" : "false");
}

/**
 * @brief Handle the runtime configuration command and save it to persistent storage.
 *
 * @param line CFG command string, in the format CFG,max_diff,delay,min_pwm,timeout,report.
 * @return None.
 */
static void handle_config(const char *line)
{
    /** New maximum adjacent-motor angle difference configuration, in degrees. */
    float new_diff;

    /** New async dispatch delay, minimum PWM, timeout and report period configuration. */
    int new_delay, new_min_pwm, new_timeout, new_report, new_start_delay;

    /** Number of fields successfully parsed by sscanf. */
    int parsed = sscanf(line, "CFG,%f,%d,%d,%d,%d,%d",
                        &new_diff, &new_delay, &new_min_pwm,
                        &new_timeout, &new_report, &new_start_delay);
    if (parsed >= 2) {
        /** Pointer to the current system configuration, used to update runtime parameters. */
        system_config_t *cfg = config_mgr_get();
        cfg->max_diff = new_diff;
        cfg->async_delay = new_delay;
        if (parsed >= 3) cfg->min_pwm = new_min_pwm;
        if (parsed >= 4) cfg->timeout_s = new_timeout;
        if (parsed >= 5) cfg->report_s = new_report;
        if (parsed >= 6) cfg->motor_start_delay = new_start_delay;

        config_mgr_save();
        gateway_broadcast_config();

        ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"config_updated\", "
                        "\"max_diff\":%.1f, \"delay\":%d, \"min_pwm\":%d, "
                        "\"timeout\":%d, \"report_rate\":%d, \"motor_start_delay\":%d}\n",
                        cfg->max_diff, cfg->async_delay, cfg->min_pwm,
                        cfg->timeout_s, cfg->report_s, cfg->motor_start_delay);
    }
}

/**
 * @brief Debug one-shot: send a SINGLE direct CAN control frame to one node,
 *        bypassing the motion queue/scheduler entirely — no status tracking,
 *        no arrival/timeout wait, no stall handling, no retry. For diagnosing
 *        whether a specific node acts on exactly one command. The normal
 *        motion path queues the move and the scheduler re-drives the node;
 *        this fires once and forgets. Command format: "ONESHOT,<id>,<height>".
 *
 * @param motor_id Target node id (1..MOTOR_TOTAL_COUNT).
 * @param height   Target height (HEIGHT_CMD_MIN..HEIGHT_CMD_MAX).
 * @return None.
 */
static void handle_oneshot(int motor_id, float height)
{
    if (motor_id < 1 || motor_id > MOTOR_TOTAL_COUNT) {
        ble_message_send("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"oneshot: id out of range\"}\n");
        return;
    }
    if (height < (float)HEIGHT_CMD_MIN || height > (float)HEIGHT_CMD_MAX) {
        ble_message_send("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"oneshot: height out of range\"}\n");
        return;
    }

    float angle = angle_from_height((int)lroundf(height));
    int16_t speed = MOTOR_DEFAULT_MAX_SPEED;

    /* Same CONTROL frame start_next_motor() builds (base_mode CONTROL +
     * position sub-mode), addressed to the single target node via data[1], but
     * sent exactly once and NOT recorded in motor_status[]/motor_queue[], so
     * gateway_update_motor_queue() never tracks, re-drives, or retries it. */
    uint8_t data[8] = {0};
    data[0] = 0x05;
    data[1] = (uint8_t)motor_id;

    uint16_t pos_raw = (uint16_t)(((angle - ANGLE_CALIB_MIN_DEG) /
                                    (ANGLE_CALIB_MAX_DEG - ANGLE_CALIB_MIN_DEG)) * 65535.0f);
    data[2] = (pos_raw >> 8) & 0xFF;
    data[3] = pos_raw & 0xFF;
    data[4] = (speed >> 8) & 0xFF;
    data[5] = speed & 0xFF;

    bool ok = gateway_can_send_checked(MASTER_CAN_ID, data, 8, 5, "oneshot_single_node");
    ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"oneshot_sent\", \"id\":%d, "
                         "\"target\":%.2f, \"ok\":%s}\n",
                         motor_id, height, ok ? "true" : "false");
}

/**
 * @brief Process a single line of command text from the host.
 *
 * @param line '\0'-terminated command string; may be a JSON action, CFG configuration, or comma-separated angle command.
 * @return None.
 */
void gateway_process_line(const char *line)
{
    /* Firmware-over-CAN update, then an XMODEM-1K transfer; runs synchronously
     * here. "OTABL," (bootloader region) is matched first because "OTA," is a
     * prefix of it. */
    if (ota_try_handle_inject_command(line)) {
        return;
    }
    if (ota_try_handle_bootloader_command(line)) {
        return;
    }
    if (ota_try_handle_command(line)) {
        return;
    }

    if (strncmp(line, "VERSION", 7) == 0) {
        const esp_app_desc_t *app_desc = esp_app_get_description();
        ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"version\", \"fw\":\"%s\"}\n",
                        app_desc->version);
        return;
    }

    if (strncmp(line, "APMVER", 6) == 0) {
        handle_apm_version_query(line);
        return;
    }

    if (strstr(line, "\"action\":\"estop\"") || strstr(line, "\"action\": \"estop\"")) {
        handle_estop();
        return;
    }

    if (strstr(line, "\"action\":\"query\"") || strstr(line, "\"action\": \"query\"")) {
        handle_query();
        return;
    }

    if (strncmp(line, "CALIB", 5) == 0) {
        handle_calibration_command(line);
        return;
    }

    if (strstr(line, "\"action\":\"calibrate\"") || strstr(line, "\"action\": \"calibrate\"") ||
        strstr(line, "\"action\":\"calibration\"") || strstr(line, "\"action\": \"calibration\"")) {
        handle_calibration();
        return;
    }

    if (strncmp(line, "CFG,", 4) == 0) {
        handle_config(line);
        return;
    }

    /* Debug single-shot: one direct CAN frame to one node, no queue/retry. */
    if (strncmp(line, "ONESHOT,", 8) == 0) {
        int id = 0;
        float h = 0.0f;
        if (sscanf(line, "ONESHOT,%d,%f", &id, &h) == 2) {
            handle_oneshot(id, h);
        }
        return;
    }

    /** Command timestamp, used to prevent old commands from overriding new ones. */
    long long ts;

    /** Target angles for the six motors, in degrees; -1 means the corresponding motor does not act. */
    float a1, a2, a3, a4, a5, a6;

    /** Optional adjacent-motor angle difference limit for this command, in degrees; less than 0 means use the default configuration. */
    float dynamic_limit = -1.0f;

    /** Number of fields successfully parsed by sscanf. */
    int parsed = sscanf(line, "%lld,%f,%f,%f,%f,%f,%f,%f",
                        &ts, &a1, &a2, &a3, &a4, &a5, &a6, &dynamic_limit);

    if (parsed >= 7) {
        /** Pointer to the current system configuration, used to read the default adjacent angle difference limit. */
        system_config_t *cfg = config_mgr_get();

        /** Adjacent angle difference limit actually used for this command. */
        float limit = (parsed == 8 && dynamic_limit >= 0.0f)
                      ? dynamic_limit : cfg->max_diff;
        execute_gateway_commands(ts, a1, a2, a3, a4, a5, a6, limit);
    }
}

void gateway_estop(void)
{
    handle_estop();  
    ble_message_send("{\"motor\":\"DC\",\"status\":\"estop\",\"msg\":\"Emergency stop triggered\"}n");
}
