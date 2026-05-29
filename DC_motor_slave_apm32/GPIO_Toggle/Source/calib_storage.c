#include "calib_storage.h"
#include "apm32f10x_fmc.h"
#include <string.h>

#define CALIB_STORAGE_FLASH_BASE      0x08000000UL
#define CALIB_STORAGE_FLASH_SIZE      (128UL * 1024UL)
#define CALIB_STORAGE_PAGE_SIZE       1024UL
#define CALIB_STORAGE_ADDRESS         (CALIB_STORAGE_FLASH_BASE + CALIB_STORAGE_FLASH_SIZE - CALIB_STORAGE_PAGE_SIZE)
#define CALIB_STORAGE_MAGIC           0x43414C31UL
#define CALIB_STORAGE_VERSION         1UL

typedef struct
{
    uint32_t magic;
    uint32_t version;
    calib_storage_map_t map;
    uint32_t crc;
} calib_storage_record_t;

static uint32_t CalibStorageCrc32(const void *data, uint32_t length)
{
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFUL;
    uint32_t i;
    uint8_t bit;

    for (i = 0U; i < length; i++)
    {
        crc ^= bytes[i];
        for (bit = 0U; bit < 8U; bit++)
        {
            if ((crc & 1UL) != 0UL)
            {
                crc = (crc >> 1) ^ 0xEDB88320UL;
            }
            else
            {
                crc >>= 1;
            }
        }
    }

    return ~crc;
}

static uint8_t CalibStorageRecordIsValid(const calib_storage_record_t *record)
{
    uint32_t crc;

    if (record == 0)
    {
        return 0U;
    }
    if ((record->magic != CALIB_STORAGE_MAGIC) || (record->version != CALIB_STORAGE_VERSION))
    {
        return 0U;
    }

    crc = CalibStorageCrc32(record, (uint32_t)sizeof(calib_storage_record_t) - (uint32_t)sizeof(uint32_t));
    return (crc == record->crc) ? 1U : 0U;
}

uint8_t CalibStorageLoad(calib_storage_map_t *map)
{
    const calib_storage_record_t *record = (const calib_storage_record_t *)CALIB_STORAGE_ADDRESS;

    if ((map == 0) || (CalibStorageRecordIsValid(record) == 0U))
    {
        return 0U;
    }

    *map = record->map;
    return 1U;
}

uint8_t CalibStorageSave(const calib_storage_map_t *map)
{
    calib_storage_record_t record;
    const uint32_t *words = (const uint32_t *)&record;
    uint32_t address = CALIB_STORAGE_ADDRESS;
    uint32_t i;
    FMC_STATUS_T status;

    if (map == 0)
    {
        return 0U;
    }

    memset(&record, 0xFF, sizeof(record));
    record.magic = CALIB_STORAGE_MAGIC;
    record.version = CALIB_STORAGE_VERSION;
    record.map = *map;
    record.crc = CalibStorageCrc32(&record, (uint32_t)sizeof(calib_storage_record_t) - (uint32_t)sizeof(uint32_t));

    FMC_Unlock();
    FMC_ClearStatusFlag((uint32_t)FMC_FLAG_OC | (uint32_t)FMC_FLAG_PE | (uint32_t)FMC_FLAG_WPE);

    status = FMC_ErasePage(CALIB_STORAGE_ADDRESS);
    if (status == FMC_STATUS_COMPLETE)
    {
        for (i = 0U; i < (uint32_t)(sizeof(record) / sizeof(uint32_t)); i++)
        {
            status = FMC_ProgramWord(address, words[i]);
            if (status != FMC_STATUS_COMPLETE)
            {
                break;
            }
            address += sizeof(uint32_t);
        }
    }

    FMC_Lock();

    if (status != FMC_STATUS_COMPLETE)
    {
        return 0U;
    }

    return CalibStorageRecordIsValid((const calib_storage_record_t *)CALIB_STORAGE_ADDRESS);
}

void CalibStorageClear(void)
{
    FMC_Unlock();
    FMC_ClearStatusFlag((uint32_t)FMC_FLAG_OC | (uint32_t)FMC_FLAG_PE | (uint32_t)FMC_FLAG_WPE);
    (void)FMC_ErasePage(CALIB_STORAGE_ADDRESS);
    FMC_Lock();
}
