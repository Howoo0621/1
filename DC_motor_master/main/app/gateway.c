#include "gateway.h"
#include "app_config.h"
#include "board_config.h"
#include "config_mgr.h"
#include "height_map.h"
#include "indicator.h"
#include "hal_can.h"
#include "hal_system.h"
#include "hal_sensor.h"
#include "ble_message.h"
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

/** @brief 最近一次有效运动命令的时间戳，用于拒绝过期或乱序命令�?*/
static long long last_valid_timestamp = 0;

/** @brief 电机任务队列项结构体 */
typedef struct {
    uint8_t motor_id;      /**< 电机 ID (1-6) */
    float target_angle;    /**< 目标角度 */
    int16_t max_speed;     /**< 最大速度 */
    bool valid;            /**< 该任务是否有�?*/
} motor_task_t;

/** @brief 电机任务队列，最�?个电�?*/
static motor_task_t motor_queue[MOTOR_TOTAL_COUNT];

/** @brief 当前正在执行的电机索引，-1表示无电机运�?*/
static int8_t current_motor_index = -1;

/** @brief 当前电机状态跟踪，用于判断是否到位 */
static uint8_t motor_status[MOTOR_TOTAL_COUNT];

/** @brief 电机传感器错误标志，true表示该电机传感器有故障 */
static bool motor_sensor_error[MOTOR_TOTAL_COUNT];


/** @brief 等待电机到位的超时计数器（毫秒） */
static uint32_t motor_wait_timeout = 0;

/** @brief 电机启动延迟计数器（毫秒），用于相邻电机启动间隔 */
static uint32_t motor_start_delay_counter = 0;

/** @brief 队列完成标志，防止重复输�?queue_complete 消息 */
static bool queue_completed = false;

/** @brief 单个电机最大等待时间（毫秒），超过则跳�?*/
#define MOTOR_WAIT_TIMEOUT_MS 10000

typedef struct {
    float forward_raw;
    float reverse_raw;
    bool  has_forward;
    bool  has_reverse;
} calib_progress_t;

static calib_progress_t s_calib_progress[MOTOR_TOTAL_COUNT];
static bool  s_calibration_active = false;
static bool  s_calibration_pending = false;
static uint32_t s_calibration_started_ms = 0;
static uint8_t s_calibration_finished_mask = 0;

#define CALIBRATION_START_GRACE_MS 50U
#define CALIBRATION_TIMEOUT_MS 30000U

static bool gateway_can_send_checked(uint32_t id, const uint8_t *data, uint8_t len,
                                     uint32_t timeout_ms, const char *context);
static void gateway_clear_calib_progress(uint8_t motor_id);
static float gateway_unpack_angle_x100(const uint8_t *bytes);
static float gateway_unpack_u16_x100(const uint8_t *bytes);
static void gateway_pack_u16_x100(float angle, uint8_t *out);
static void gateway_emit_calibration_limit(uint8_t motor_id, const char *direction,
                                           float raw_angle, uint16_t raw_count);
static void gateway_emit_calibration_started_all(void);
static void gateway_emit_calibrated(uint8_t motor_id, float reverse_raw, float forward_raw, float raw_span);
static void handle_estop(void);

static void gateway_pack_u16_x100(float angle, uint8_t *out)
{
    float clamped = angle;
    if (clamped < 0.0f) {
        clamped = 0.0f;
    }
    if (clamped > 360.0f) {
        clamped = 360.0f;
    }
    uint16_t value = (uint16_t)lroundf(clamped * 100.0f);
    out[0] = (uint8_t)(value & 0xFF);
    out[1] = (uint8_t)((value >> 8) & 0xFF);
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

    handle_estop();
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        gateway_clear_calib_progress((uint8_t)(i + 1));
    }
    gateway_emit_calibration_started_all();

    uint8_t data[8] = {0};
    data[0] = 0x02;
    data[1] = 0x00;
    data[4] = CAN_CONFIG_CMD_CALIBRATE;
    if (gateway_can_send_checked(0x000, data, 8, 20, "calibration_broadcast")) {
        s_calibration_started_ms = hal_system_get_tick_ms();
        s_calibration_finished_mask = 0;
        s_calibration_pending = true;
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
 * @brief 发�?CAN 帧并在失败时通过串口 JSON 上报，避免总线问题静默发生�? *
 * @param id CAN �?ID�? 
 * @param data CAN 数据缓冲区�?
 *   @param len CAN 数据长度�? 
 *  @param timeout_ms 发送等待超时时间，单位毫秒�? 
 *  @param context 当前发送动作说明，用于故障定位�? 
 *  @return true 发送成功；false 发送失败�? * */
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
    
    // 通过UART和BLE同时发送错误消�?    
    ble_message_send(error_msg);
    
    return false;
}

/**
 * @brief 初始化网关模块内部状态�? *
 * @param 无�? * @return 无�? */
void gateway_init(void)
{
    last_valid_timestamp = 0;
    current_motor_index = -1;
    motor_wait_timeout = 0;
    motor_start_delay_counter = 0;
    queue_completed = false;
    // 初始化电机队列和状态
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        motor_queue[i].valid = false;
        motor_status[i] = 0; // 0=standby
        motor_sensor_error[i] = false;
    }
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        gateway_clear_calib_progress((uint8_t)(i + 1));
    }
}

/**
 * @brief 通过 CAN 广播当前系统配置到所有从节点�? *
 * @param 无�? * @return 无�? */
void gateway_broadcast_config(void)
{
    /** 当前系统配置指针，用于填充广播配置帧�?*/
    system_config_t *cfg = config_mgr_get();

    /** CAN 配置广播数据帧，包含命令码、最�?PWM、超时和上报周期�?*/
    uint8_t data[8] = {0};

    data[0] = 0x02;
    data[1] = 0x00;
    data[2] = (cfg->min_pwm >> 8) & 0xFF;
    data[3] = cfg->min_pwm & 0xFF;
    data[4] = 0;
    data[5] = 0;
    data[6] = (uint8_t)cfg->timeout_s;
    data[7] = (uint8_t)cfg->report_s;

    gateway_can_send_checked(0x000, data, 8, 5, "broadcast_or_command");
}

/**
 * @brief 检�?CAN 控制器健康状态，并在停止或总线关闭时尝试恢复�? *
 * @param 无�? * @return 无�? */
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
             if (tec > 96|| rec > 96) {
                 snprintf(error_msg, sizeof(error_msg),
                          "{\"motor\":\"DC\", \"status\":\"warning\", \"msg\":\"CAN error: TEC=%d, REC=%d\"}\n",
                          tec, rec);
                 ble_message_send(error_msg);
             }
         }
     }
 }

/**
 * @brief 轮询并处�?CAN 总线接收到的所有反馈帧�? *
 * @param 无�? * @return 无�? */
void gateway_can_rx_handler(void)
{
    gateway_process_pending_calibration();

    /** 接收到的 CAN �?ID�?*/
    uint32_t id;

    /** 接收到的 CAN 数据和数据长度�?*/
    uint8_t  data[8], len;

    while (hal_can_receive(&id, data, &len, 0)) {
        if (id == 0x000 && len >= 5 && data[0] == 0x02 &&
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

        if (id >= 0x101 && id <= 0x106) {
            uint8_t motor_id = (uint8_t)(id - 0x100);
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
                    if ((s_calibration_finished_mask & ((1U << MOTOR_TOTAL_COUNT) - 1U)) ==
                        ((1U << MOTOR_TOTAL_COUNT) - 1U)) {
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

            /** 从协议第 0 字节�?3 位解析出的节点状态�?*/
            uint8_t rx_status = data[0] >> 5;

            /** 节点位置原始值，0 �?65535 映射�?0 �?360 度�?*/
            uint16_t pos_raw  = (data[2] << 8) | data[3];

            /** 节点当前角度，单位度�?*/
            float current_angle = ANGLE_CALIB_MIN_DEG +
                                  (pos_raw / 65535.0f) * (ANGLE_CALIB_MAX_DEG - ANGLE_CALIB_MIN_DEG);
            int current_height = height_from_angle(current_angle);

            /** 节点状态字符串，用于串�?JSON 状态上报�?*/
            const char *status_str = "running";
            bool is_sensor_error = false;

            if (rx_status == 2)      status_str = "arrived";
            else if (rx_status == 0) status_str = "standby";
            else if (rx_status == 3) status_str = "error";
            else if (rx_status == 4) {
                status_str = "sensor_error";
                is_sensor_error = true;
            }

            // 更新电机状态跟踪
            if (id >= 1 && id <= MOTOR_TOTAL_COUNT) {
                motor_status[id - 1] = rx_status;
                
                // 更新传感器错误标志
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
 * @brief 发送本机电机状态反�?CAN 帧�? *
 * @param base_mode 基础模式字段，占用协议低 2 位�? * @param status_code 状态码字段，占用协议高 3 位�? * @return 无�? */

/**
 * @brief 启动队列中的下一个电机任务�? *
 * @param 无�? * @return 无�? */
static void start_next_motor(void)
{    
    // 检查是否需要延时
    if (motor_start_delay_counter > 0) {
        motor_start_delay_counter -= CONTROL_LOOP_MS;
        if (motor_start_delay_counter > CONTROL_LOOP_MS) {
            return;
        }
        motor_start_delay_counter = 0;
    }
    // 查找下一个有效任务
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        if (motor_queue[i].valid) {
            current_motor_index = i;
            motor_wait_timeout = 0;
            
            uint8_t motor_id = motor_queue[i].motor_id;
            float angle = motor_queue[i].target_angle;
            int16_t speed = motor_queue[i].max_speed;
            
            ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_start\", \"id\":%d, \"target\":%.2f}\n",
                            motor_id, angle);
            
            // 所有电机（含ID1）统一通过CAN下发，由从机执行
            uint8_t data[8] = {0};
            data[0] = 0x05;
            data[1] = motor_id;

            uint16_t pos_raw = (uint16_t)(((angle - ANGLE_CALIB_MIN_DEG) /
                                            (ANGLE_CALIB_MAX_DEG - ANGLE_CALIB_MIN_DEG)) * 65535.0f);
            data[2] = (pos_raw >> 8) & 0xFF;
            data[3] = pos_raw & 0xFF;
            data[4] = (speed >> 8) & 0xFF;
            data[5] = speed & 0xFF;

            gateway_can_send_checked(0x000, data, 8, 5, "broadcast_or_command");
            motor_status[motor_id - 1] = MOTOR_STATUS_RUNNING;
            
            return;
        }
    }
    
    // 没有更多任务
    current_motor_index = -1;
    
    // 只在第一次输出 queue_complete 消息
    if (!queue_completed) {
        queue_completed = true;
        ble_message_send("{\"motor\":\"DC\", \"status\":\"queue_complete\", \"msg\":\"All motors completed\"}\n");
    }
}

/**
 * @brief 更新电机队列调度器，检查当前电机状态并启动下一个电机�? *
 * @param 无�? * @return 无�? */
void gateway_update_motor_queue(void)
{
    if (current_motor_index == -1) {
        // 没有正在执行的任务，尝试启动下一个
        start_next_motor();
        return;
    }
    // 检查当前电机是否完�?   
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
        // 电机堵转，跳过该任务
        ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_skip\", \"id\":%d, \"msg\":\"Motor stalled\"}\n", motor_id);
        motor_queue[current_motor_index].valid = false;
        current_motor_index = -1;
        
        // 设置启动延迟
        system_config_t *cfg = config_mgr_get();
        motor_start_delay_counter = cfg->motor_start_delay;
        
        // 启动下一个电机
        start_next_motor();
    } 
    else {
        // 电机正在运行，检查超�?       
        motor_wait_timeout += CONTROL_LOOP_MS;
        if (motor_wait_timeout > MOTOR_WAIT_TIMEOUT_MS) {
            ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_timeout\", \"id\":%d, \"msg\":\"Motor timeout, skipping\"}\n", motor_id);
            motor_queue[current_motor_index].valid = false;
            current_motor_index = -1;
            
            // 设置启动延迟
            system_config_t *cfg = config_mgr_get();
            motor_start_delay_counter = cfg->motor_start_delay;
            
            // 启动下一个电机
            start_next_motor();
        }
    }
}


/**
 * @brief 执行已经解析出的多电机目标角度命令�? *
 * @param ts 命令时间戳，用于�?last_valid_timestamp 比较，防止旧命令覆盖新命令�? * @param a1 1 号电机目标角度，单位度；-1 表示不控制该电机�? * @param a2 2 号电机目标角度，单位度；-1 表示不控制该电机�? * @param a3 3 号电机目标角度，单位度；-1 表示不控制该电机�? * @param a4 4 号电机目标角度，单位度；-1 表示不控制该电机�? * @param a5 5 号电机目标角度，单位度；-1 表示不控制该电机�? * @param a6 6 号电机目标角度，单位度；-1 表示不控制该电机�? * @param current_limit 本次命令允许的相邻电机最大角度差，单位度�? * @return 无�? */
static void execute_gateway_commands(long long ts, float a1, float a2, float a3,
                                     float a4, float a5, float a6, float current_limit)
{
    if (last_valid_timestamp != 0 && ts <= last_valid_timestamp) {
        indicator_set(150, 0, 0, 10);
        ble_message_send("{\"motor\":\"DC\", \"status\":\"error\", \"msg\":\"Timestamp expired\"}\n");
        return;
    }
    last_valid_timestamp = ts;

    /** 六个电机的目标角度数组，索引 0 �?5 分别对应电机 ID 1 �?6�?*/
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

    // 清空现有队列
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        motor_queue[i].valid = false;
    }
    current_motor_index = -1;
    motor_start_delay_counter = 0;
    queue_completed = false;  // 重置完成标志

    // 将所有有效的电机任务加入队列
    int task_count = 0;
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        if (angles[i] != -1.0f) {
            motor_queue[i].motor_id = i + 1;
            motor_queue[i].target_angle = angles[i];
            motor_queue[i].max_speed = MOTOR_DEFAULT_MAX_SPEED;
            motor_queue[i].valid = true;
            task_count++;
        }
    }

    ble_message_send_fmt("{\"motor\":\"DC\", \"status\":\"queue_created\", \"count\":%d, \"msg\":\"Motors will run sequentially\"}\n", 
                    task_count);

    // 启动第一个电机
    start_next_motor();
}

/**
 * @brief 处理急停命令，停止本机电机并通过 CAN 广播停止命令�? *
 * @param 无�? * @return 无�? */
static void handle_estop(void)
{
    // 清空队列
    for (int i = 0; i < MOTOR_TOTAL_COUNT; i++) {
        motor_queue[i].valid = false;
    }
    current_motor_index = -1;
    motor_start_delay_counter = 0;
    queue_completed = false;  // 重置完成标志

    /** CAN 急停广播帧，命令�?0x03 表示急停�?*/
    uint8_t data[8] = {0};
    data[0] = 0x03;
    bool sent = false;
    for (int retry = 0; retry < 3&& !sent; retry++) {
        sent = gateway_can_send_checked(0x000, data, 8, 10, "estop_broadcast");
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
 * @brief 处理状态查询命令，上报本机状态并触发从节点查询广播�? *
 * @param 无�? * @return 无�? */
static void handle_calibration(void)
{
    gateway_request_calibration_broadcast();
}

static void handle_query(void)
{
    ble_message_send_fmt("{\"motor\":\"DC\", \"id\":%d, \"status\":\"queried\", \"angle\":%.2f, \"height\":%d}\n",
                    GATEWAY_JSON_ID, height_from_angle(hal_sensor_read_angle()));

    /** CAN 查询广播帧，当前仅作为空帧广播给从节点�?*/
    uint8_t data[8] = {0};
    gateway_can_send_checked(0x000, data, 8, 5, "broadcast_or_command");
}

/**
 * @brief 处理运行配置命令并保存到持久化存储�? *
 * @param line CFG 命令字符串，格式�?CFG,max_diff,delay,min_pwm,timeout,report�? * @return 无�? */
static void handle_config(const char *line)
{
    /** 新的相邻电机最大角度差配置，单位度�?*/
    float new_diff;

    /** 新的异步下发延迟、最�?PWM、超时时间和上报周期配置�?*/
    int new_delay, new_min_pwm, new_timeout, new_report, new_start_delay;

    /** sscanf 成功解析出的字段数量�?*/
    int parsed = sscanf(line, "CFG,%f,%d,%d,%d,%d,%d",
                        &new_diff, &new_delay, &new_min_pwm,
                        &new_timeout, &new_report, &new_start_delay);
    if (parsed >= 2) {
        /** 当前系统配置指针，用于更新运行参数�?*/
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
 * @brief 处理一行来自上位机的命令文本�? *
 * @param line �?'\0' 结尾的命令字符串，可�?JSON 动作、CFG 配置或逗号分隔角度命令�? * @return 无�? */
void gateway_process_line(const char *line)
{
    if (strstr(line, "\"action\":\"estop\"") || strstr(line, "\"action\": \"estop\"")) {
        handle_estop();
        return;
    }

    if (strstr(line, "\"action\":\"query\"") || strstr(line, "\"action\": \"query\"")) {
        handle_query();
        return;
    }

    if (strncmp(line, "CALIB", 5) == 0 ||
        strstr(line, "\"action\":\"calibrate\"") || strstr(line, "\"action\": \"calibrate\"") ||
        strstr(line, "\"action\":\"calibration\"") || strstr(line, "\"action\": \"calibration\"")) {
        handle_calibration();
        return;
    }

    if (strncmp(line, "CFG,", 4) == 0) {
        handle_config(line);
        return;
    }

    /** 命令时间戳，用于防止旧命令覆盖新命令�?*/
    long long ts;

    /** 六个电机的目标角度，单位度；-1 表示对应电机不动作�?*/
    float a1, a2, a3, a4, a5, a6;

    /** 本条命令可选的相邻电机角度差限制，单位度；小于 0 表示使用默认配置�?*/
    float dynamic_limit = -1.0f;

    /** sscanf 成功解析出的字段数量�?*/
    int parsed = sscanf(line, "%lld,%f,%f,%f,%f,%f,%f,%f",
                        &ts, &a1, &a2, &a3, &a4, &a5, &a6, &dynamic_limit);

    if (parsed >= 7) {
        /** 当前系统配置指针，用于读取默认相邻角度差限制�?*/
        system_config_t *cfg = config_mgr_get();

        /** 本次命令实际采用的相邻角度差限制�?*/
        float limit = (parsed == 8 && dynamic_limit >= 0.0f)
                      ? dynamic_limit : cfg->max_diff;
        execute_gateway_commands(ts, a1, a2, a3, a4, a5, a6, limit);
    }
}
