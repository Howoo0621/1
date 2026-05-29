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

uint8_t CalibStorageLoad(calib_storage_map_t *map);
uint8_t CalibStorageSave(const calib_storage_map_t *map);
void CalibStorageClear(void);

#endif /* CALIB_STORAGE_H */
