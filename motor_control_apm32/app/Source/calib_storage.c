#include "calib_storage.h"
#include "apm32f10x_fmc.h"
#include "crc32.h"
#include <string.h>

#define CALIB_STORAGE_FLASH_BASE      0x08000000UL
#define CALIB_STORAGE_FLASH_SIZE      (128UL * 1024UL)
#define CALIB_STORAGE_PAGE_SIZE       1024UL
#define CALIB_STORAGE_ADDRESS         (CALIB_STORAGE_FLASH_BASE + CALIB_STORAGE_FLASH_SIZE - CALIB_STORAGE_PAGE_SIZE)
#define CALIB_STORAGE_MAGIC           0x43414C31UL
#define CALIB_STORAGE_MAP_VERSION     1UL
#define CALIB_STORAGE_ZERO_VERSION    2UL

typedef struct
{
    uint32_t magic;
    uint32_t version;
    calib_storage_map_t map;
    uint32_t crc;
} calib_storage_map_record_t;

typedef struct
{
    uint32_t magic;
    uint32_t version;
    calib_storage_zero_t zero;
    uint32_t crc;
} calib_storage_zero_record_t;

static uint8_t CalibStorageMapRecordIsValid(const calib_storage_map_record_t *record)
{
    uint32_t crc;

    if (record == 0)
    {
        return 0U;
    }
    if ((record->magic != CALIB_STORAGE_MAGIC) ||
        (record->version != CALIB_STORAGE_MAP_VERSION))
    {
        return 0U;
    }

    crc = Crc32Compute(record, (uint32_t)sizeof(calib_storage_map_record_t) -
                       (uint32_t)sizeof(uint32_t));
    return (crc == record->crc) ? 1U : 0U;
}

static uint8_t CalibStorageZeroRecordIsValid(const calib_storage_zero_record_t *record)
{
    uint32_t crc;

    if (record == 0)
    {
        return 0U;
    }
    if ((record->magic != CALIB_STORAGE_MAGIC) ||
        (record->version != CALIB_STORAGE_ZERO_VERSION))
    {
        return 0U;
    }

    crc = Crc32Compute(record, (uint32_t)sizeof(calib_storage_zero_record_t) -
                       (uint32_t)sizeof(uint32_t));
    return (crc == record->crc) ? 1U : 0U;
}

static uint8_t CalibStorageWriteRecord(const void *record, uint32_t size)
{
    const uint32_t *words = (const uint32_t *)record;
    uint32_t address = CALIB_STORAGE_ADDRESS;
    uint32_t i;
    FMC_STATUS_T status;

    if ((record == 0) || ((size % sizeof(uint32_t)) != 0U))
    {
        return 0U;
    }

    FMC_Unlock();
    FMC_ClearStatusFlag((uint32_t)FMC_FLAG_OC | (uint32_t)FMC_FLAG_PE |
                        (uint32_t)FMC_FLAG_WPE);

    status = FMC_ErasePage(CALIB_STORAGE_ADDRESS);
    if (status == FMC_STATUS_COMPLETE)
    {
        for (i = 0U; i < (size / sizeof(uint32_t)); i++)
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
    return (status == FMC_STATUS_COMPLETE) ? 1U : 0U;
}

uint8_t CalibStorageLoad(calib_storage_map_t *map)
{
    const calib_storage_map_record_t *record =
        (const calib_storage_map_record_t *)CALIB_STORAGE_ADDRESS;

    if ((map == 0) || (CalibStorageMapRecordIsValid(record) == 0U))
    {
        return 0U;
    }

    *map = record->map;
    return 1U;
}

uint8_t CalibStorageSave(const calib_storage_map_t *map)
{
    calib_storage_map_record_t record;

    if (map == 0)
    {
        return 0U;
    }

    memset(&record, 0xFF, sizeof(record));
    record.magic = CALIB_STORAGE_MAGIC;
    record.version = CALIB_STORAGE_MAP_VERSION;
    record.map = *map;
    record.crc = Crc32Compute(&record, (uint32_t)sizeof(calib_storage_map_record_t) -
                              (uint32_t)sizeof(uint32_t));

    if (CalibStorageWriteRecord(&record, (uint32_t)sizeof(record)) == 0U)
    {
        return 0U;
    }

    return CalibStorageMapRecordIsValid(
        (const calib_storage_map_record_t *)CALIB_STORAGE_ADDRESS);
}

uint8_t CalibStorageLoadZero(calib_storage_zero_t *zero)
{
    const calib_storage_zero_record_t *record =
        (const calib_storage_zero_record_t *)CALIB_STORAGE_ADDRESS;

    if ((zero == 0) || (CalibStorageZeroRecordIsValid(record) == 0U))
    {
        return 0U;
    }

    *zero = record->zero;
    return 1U;
}

uint8_t CalibStorageSaveZero(const calib_storage_zero_t *zero)
{
    calib_storage_zero_record_t record;

    if (zero == 0)
    {
        return 0U;
    }

    memset(&record, 0xFF, sizeof(record));
    record.magic = CALIB_STORAGE_MAGIC;
    record.version = CALIB_STORAGE_ZERO_VERSION;
    record.zero = *zero;
    record.crc = Crc32Compute(&record, (uint32_t)sizeof(calib_storage_zero_record_t) -
                              (uint32_t)sizeof(uint32_t));

    if (CalibStorageWriteRecord(&record, (uint32_t)sizeof(record)) == 0U)
    {
        return 0U;
    }

    return CalibStorageZeroRecordIsValid(
        (const calib_storage_zero_record_t *)CALIB_STORAGE_ADDRESS);
}
