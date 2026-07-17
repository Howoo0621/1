#ifndef CALIB_STORAGE_H
#define CALIB_STORAGE_H

#include <stdint.h>

typedef struct
{
    float raw_at_min_deg;
    float raw_at_max_deg;
    float mapped_min_deg;
    float mapped_max_deg;
} calib_storage_map_t;

typedef struct
{
    uint16_t zero_raw;
    int8_t raw_direction;
    uint8_t reserved;
    uint32_t raw_full_scale;
} calib_storage_zero_t;

uint8_t CalibStorageLoad(calib_storage_map_t *map);
uint8_t CalibStorageSave(const calib_storage_map_t *map);
uint8_t CalibStorageLoadZero(calib_storage_zero_t *zero);
uint8_t CalibStorageSaveZero(const calib_storage_zero_t *zero);

#endif /* CALIB_STORAGE_H */
