#include "hal_storage.h"
#include "nvs_flash.h"
#include "nvs.h"

/** @brief NVS namespace handle, used to read and write configuration key-values. */
static nvs_handle_t storage_handle;

/** @brief Whether NVS has been opened successfully; read/write interfaces fail directly when not open. */
static bool is_open = false;

/**
 * @brief Initialize the persistent storage module and open the default namespace.
 *
 * @param None.
 * @return None.
 */
void hal_storage_init(void)
{
    /** NVS initialization result, used to decide whether to erase and re-initialize. */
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
 * @brief Read a 32-bit signed integer from persistent storage.
 *
 * @param key Configuration item key string.
 * @param value Output parameter; on success, the value for the key is written here.
 * @return true on success; false if storage is not open, the key does not exist, or the read fails.
 */
bool hal_storage_read_i32(const char *key, int32_t *value)
{
    if (!is_open) return false;
    return nvs_get_i32(storage_handle, key, value) == ESP_OK;
}

/**
 * @brief Write a 32-bit signed integer to persistent storage.
 *
 * @param key Configuration item key string.
 * @param value Value to write.
 * @return true if written to cache successfully; false if storage is not open or the write fails.
 */
bool hal_storage_write_i32(const char *key, int32_t value)
{
    if (!is_open) return false;
    return nvs_set_i32(storage_handle, key, value) == ESP_OK;
}

/**
 * @brief Commit written configuration so it is actually saved to non-volatile storage.
 *
 * @param None.
 * @return None.
 */
void hal_storage_commit(void)
{
    if (is_open)
        nvs_commit(storage_handle);
}
