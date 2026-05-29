#pragma once

#include <stdint.h>
#include <stdbool.h>

/**
 * @file hal_ble.h
 * @brief BLE透传硬件抽象层接口
 * 
 * 本模块实现符合蓝牙SIG标准的BLE GATT透传服务，
 * 支持iOS和Android设备连接，易于通过国际蓝牙认证。
 */

/**
 * @brief BLE连接状态枚举
 */
typedef enum {
    HAL_BLE_DISCONNECTED = 0,  /**< 未连接 */
    HAL_BLE_ADVERTISING,       /**< 广播中 */
    HAL_BLE_CONNECTED          /**< 已连接 */
} hal_ble_state_t;

/**
 * @brief BLE接收数据回调函数类型
 * 
 * @param data 接收到的数据缓冲区
 * @param len 数据长度
 */
typedef void (*hal_ble_rx_callback_t)(const uint8_t *data, uint16_t len);

/**
 * @brief 初始化BLE透传服务
 * 
 * 配置BLE协议栈，创建GATT服务和特征值，
 * 开始广播等待iOS设备连接。
 * 
 * @param rx_callback 接收数据回调函数
 * @return true 初始化成功，false 失败
 */
bool hal_ble_init(hal_ble_rx_callback_t rx_callback);

/**
 * @brief 通过BLE发送数据
 * 
 * 使用GATT Notification方式向已连接的iOS设备发送数据。
 * 
 * @param data 待发送数据缓冲区
 * @param len 数据长度（建议不超过512字节）
 * @return true 发送成功，false 失败（未连接或缓冲区满）
 */
bool hal_ble_send(const uint8_t *data, uint16_t len);

/**
 * @brief 获取当前BLE连接状态
 * 
 * @return hal_ble_state_t 当前状态
 */
hal_ble_state_t hal_ble_get_state(void);

/**
 * @brief 断开当前BLE连接
 * 
 * 主动断开与iOS设备的连接，并重新开始广播。
 */
void hal_ble_disconnect(void);

/**
 * @brief 设置BLE设备名称
 * 
 * 修改广播中的设备名称，iOS设备扫描时可见。
 * 
 * @param name 设备名称（最长31字节）
 * @return true 设置成功，false 失败
 */
bool hal_ble_set_device_name(const char *name);

/**
 * @brief 获取已连接设备的MAC地址
 * 
 * @param mac_addr 输出缓冲区（至少6字节）
 * @return true 获取成功，false 未连接
 */
bool hal_ble_get_peer_addr(uint8_t *mac_addr);
