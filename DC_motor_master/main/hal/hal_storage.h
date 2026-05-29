#pragma once

#include <stdint.h>
#include <stdbool.h>

/*
 * 持久化存储硬件抽象层接口。
 * 封装键值型 Flash 存储；ESP32 平台使用 NVS，其他平台可替换为 EEPROM 或 Flash。
 */

/**
 * @brief 初始化持久化存储模块并打开默认命名空间。
 *
 * @param 无。
 * @return 无。
 */
void hal_storage_init(void);

/**
 * @brief 从持久化存储读取 32 位有符号整数。
 *
 * @param key 配置项键名字符串。
 * @param value 输出参数，读取成功时写入键对应的数值。
 * @return true 读取成功；false 存储未打开、键不存在或读取失败。
 */
bool hal_storage_read_i32(const char *key, int32_t *value);

/**
 * @brief 向持久化存储写入 32 位有符号整数。
 *
 * @param key 配置项键名字符串。
 * @param value 需要写入的数值。
 * @return true 写入缓存成功；false 存储未打开或写入失败。
 */
bool hal_storage_write_i32(const char *key, int32_t value);

/**
 * @brief 提交已写入的配置，使其真正保存到非易失性存储。
 *
 * @param 无。
 * @return 无。
 */
void hal_storage_commit(void);
