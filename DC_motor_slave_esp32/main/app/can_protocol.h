/**
 * @file can_protocol.h
 * @brief CAN 协议解析与反馈帧生成模块接口
 *
 * 定义 CAN 通信协议的帧结构解析和反馈数据组装逻辑。
 * 协议帧格式与具体硬件无关，通过 HAL CAN 接口进行收发。
 *
 * 帧类型定义 (base_mode):
 *   - 0x00: 查询帧
 *   - 0x01: 控制帧
 *   - 0x02: 配置帧
 *   - 0x03: 急停帧
 */

#ifndef CAN_PROTOCOL_H
#define CAN_PROTOCOL_H

#include <stdint.h>
#include <stdbool.h>
#include "app/motor_controller.h"

/* =========================================================================
 *  CAN 帧 Base Mode 定义
 * ========================================================================= */

/** @brief 查询帧：主控请求从机上报当前状态 */
#define CAN_CMD_QUERY    0x00

/** @brief 控制帧：主控下发运动指令 */
#define CAN_CMD_CONTROL  0x01

/** @brief 配置帧：主控下发参数配置 */
#define CAN_CMD_CONFIG   0x02

/** @brief 急停帧：主控命令立即停止 */
#define CAN_CMD_ESTOP    0x03

/** @brief 主控的 CAN ID */
#define MASTER_CAN_ID    0x000

/** @brief 广播地址，所有从机都响应 */
#define BROADCAST_ID     0x00

/* =========================================================================
 *  协议解析结果结构体
 * ========================================================================= */

/** @brief CAN 指令解析后的结构化数据 */
typedef struct {
    uint8_t  base_mode;    /**< 帧类型: CAN_CMD_QUERY/CONTROL/CONFIG/ESTOP */
    uint8_t  sub_mode;     /**< 子模式 (仅控制帧有效): 0速度/1位置/2时间约束 */
    uint8_t  target_id;    /**< 目标电机 ID (0x00 为广播) */
    float    target_angle; /**< 目标角度 (度)，从位置原始值转换 */
    int16_t  value;        /**< 速度值(模式0/1) 或 时间(模式2, ms) */
    uint16_t config_pwm;   /**< 配置帧：死区补偿 PWM 值 */
    uint8_t  config_ext_cmd;  /**< 配置帧扩展命令，0 表示普通配置 */
    uint8_t  config_timeout_s;  /**< 配置帧：超时时间 (秒) */
    uint8_t  config_report_s;   /**< 配置帧：上报间隔 (秒) */
    bool     valid;        /**< 解析是否成功 */
} can_cmd_t;

/**
 * @brief 处理 CAN 总线状态（Bus-Off 恢复）
 *
 * 检查 CAN 总线是否处于 Bus-Off 或 Stopped 状态，
 * 如果是则自动发起恢复或重新启动。
 * 应在主循环中周期性调用。
 */
void can_proto_check_bus_health(void);

/**
 * @brief 尝试接收并解析一帧 CAN 指令
 *
 * 从 CAN 接收队列取出一帧，过滤出主控发送给本机（或广播）的帧，
 * 并解析为结构化指令。
 *
 * @param cmd  指向指令结果缓冲区的指针，成功时填充解析后的数据
 * @return  true 表示成功接收并解析到一条有效指令，false 表示无数据或非本机指令
 */
bool can_proto_receive_cmd(can_cmd_t *cmd);

/**
 * @brief 发送状态反馈帧
 *
 * 组装并发送一帧反馈数据到 CAN 总线，包含当前位置、速度、状态等信息。
 *
 * 反馈帧格式 (8 字节):
 *   - Byte 0: [7:5]状态码 | [4]保留 | [3:2]子模式 | [1:0]回显基础指令
 *   - Byte 1: 电流 (预留，当前填 0)
 *   - Byte 2~3: 实际位置 (16位，0~65535 映射 0~360度)
 *   - Byte 4~5: 实际 PWM 输出 (有符号 16 位)
 *   - Byte 6: 温度 (预留，当前填 0)
 *   - Byte 7: 电压 (预留，当前填 0)
 *
 * @param ctrl         指向电机控制器结构体的指针，读取当前状态
 * @param base_mode    回显的基础指令类型
 * @param status_code  当前电机状态码
 */
void can_proto_send_feedback(const motor_ctrl_t *ctrl,
                             uint8_t base_mode, uint8_t status_code);

/**
 * @brief 上报标定过程某一方向到限（事件帧 0x100+ID）。
 *
 * @param direction 0=正转极限，1=反转极限。
 * @param raw_angle 原始编码器角度（度）。
 */
void can_proto_send_calibration_limit(uint8_t direction, float raw_angle);

/**
 * @brief 上报标定完成结果（事件帧 0x100+ID）。
 *
 * 成功时 data[2..7] 依次为反转/正转极限角、行程差（各 uint16，单位 0.01°）。
 */
void can_proto_send_calibration_result(bool ok,
                                       float reverse_raw,
                                       float forward_raw,
                                       float raw_span);

#endif /* CAN_PROTOCOL_H */
