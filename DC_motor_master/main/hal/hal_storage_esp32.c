#include "hal_storage.h"
#include "nvs_flash.h"
#include "nvs.h"

/** @brief NVS 命名空间句柄，用于读写配置键值。 */
static nvs_handle_t storage_handle;

/** @brief NVS 是否已经成功打开；未打开时读写接口直接失败。 */
static bool is_open = false;

/**
 * @brief 初始化持久化存储模块并打开默认命名空间。
 *
 * @param 无。
 * @return 无。
 */
void hal_storage_init(void)
{
    /** NVS 初始化结果，用于判断是否需要擦除并重新初始化。 */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    if (nvs_open("storage", NVS_READWRITE, &storage_handle) == ESP_OK)
        is_open = true;
}

/**
 * @brief 从持久化存储读取 32 位有符号整数。
 *
 * @param key 配置项键名字符串。
 * @param value 输出参数，读取成功时写入键对应的数值。
 * @return true 读取成功；false 存储未打开、键不存在或读取失败。
 */
bool hal_storage_read_i32(const char *key, int32_t *value)
{
    if (!is_open) return false;
    return nvs_get_i32(storage_handle, key, value) == ESP_OK;
}

/**
 * @brief 向持久化存储写入 32 位有符号整数。
 *
 * @param key 配置项键名字符串。
 * @param value 需要写入的数值。
 * @return true 写入缓存成功；false 存储未打开或写入失败。
 */
bool hal_storage_write_i32(const char *key, int32_t value)
{
    if (!is_open) return false;
    return nvs_set_i32(storage_handle, key, value) == ESP_OK;
}

/**
 * @brief 提交已写入的配置，使其真正保存到非易失性存储。
 *
 * @param 无。
 * @return 无。
 */
void hal_storage_commit(void)
{
    if (is_open)
        nvs_commit(storage_handle);
}
