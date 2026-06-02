#pragma once

#include <stdint.h>
#include <stdbool.h>

/*
 * Persistent storage hardware abstraction layer interface.
 * Wraps key-value Flash storage; the ESP32 platform uses NVS, while other
 * platforms can substitute EEPROM or Flash.
 */

/**
 * @brief Initialize the persistent storage module and open the default namespace.
 *
 * @param None.
 * @return None.
 */
void hal_storage_init(void);

/**
 * @brief Read a 32-bit signed integer from persistent storage.
 *
 * @param key Configuration item key string.
 * @param value Output parameter; on success, the value for the key is written here.
 * @return true on success; false if storage is not open, the key does not exist, or the read fails.
 */
bool hal_storage_read_i32(const char *key, int32_t *value);

/**
 * @brief Write a 32-bit signed integer to persistent storage.
 *
 * @param key Configuration item key string.
 * @param value Value to write.
 * @return true if written to cache successfully; false if storage is not open or the write fails.
 */
bool hal_storage_write_i32(const char *key, int32_t value);

/**
 * @brief Commit written configuration so it is actually saved to non-volatile storage.
 *
 * @param None.
 * @return None.
 */
void hal_storage_commit(void);
