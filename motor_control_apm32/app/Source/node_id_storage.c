#include "node_id_storage.h"
#include "ota_layout.h"
#include "apm32f10x_fmc.h"
#include <string.h>

/* Mirrors calib_storage.c: a magic + version + value + CRC32 record in a
 * dedicated flash page. The id is stored as a 32-bit word for alignment. */
#define NODE_ID_STORAGE_ADDRESS   OTA_NODEID_BASE
#define NODE_ID_STORAGE_MAGIC     0x4E494431UL   /* "NID1" */
#define NODE_ID_STORAGE_VERSION   1UL

typedef struct
{
    uint32_t magic;
    uint32_t version;
    uint32_t id;
    uint32_t crc;
} node_id_record_t;

static uint32_t NodeIdStorageCrc32(const void *data, uint32_t length)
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

static uint8_t NodeIdStorageRecordIsValid(const node_id_record_t *record)
{
    uint32_t crc;

    if (record == 0)
    {
        return 0U;
    }
    if ((record->magic != NODE_ID_STORAGE_MAGIC) || (record->version != NODE_ID_STORAGE_VERSION))
    {
        return 0U;
    }

    crc = NodeIdStorageCrc32(record, (uint32_t)sizeof(node_id_record_t) - (uint32_t)sizeof(uint32_t));
    return (crc == record->crc) ? 1U : 0U;
}

uint8_t NodeIdStorageLoad(uint8_t *id)
{
    const node_id_record_t *record = (const node_id_record_t *)NODE_ID_STORAGE_ADDRESS;

    if ((id == 0) || (NodeIdStorageRecordIsValid(record) == 0U))
    {
        return 0U;
    }
    if (record->id > 0xFFUL)
    {
        return 0U;
    }

    *id = (uint8_t)record->id;
    return 1U;
}

uint8_t NodeIdStorageSave(uint8_t id)
{
    node_id_record_t record;
    const uint32_t *words = (const uint32_t *)&record;
    uint32_t address = NODE_ID_STORAGE_ADDRESS;
    uint32_t i;
    FMC_STATUS_T status;

    memset(&record, 0xFF, sizeof(record));
    record.magic = NODE_ID_STORAGE_MAGIC;
    record.version = NODE_ID_STORAGE_VERSION;
    record.id = (uint32_t)id;
    record.crc = NodeIdStorageCrc32(&record, (uint32_t)sizeof(node_id_record_t) - (uint32_t)sizeof(uint32_t));

    FMC_Unlock();
    FMC_ClearStatusFlag((uint32_t)FMC_FLAG_OC | (uint32_t)FMC_FLAG_PE | (uint32_t)FMC_FLAG_WPE);

    status = FMC_ErasePage(NODE_ID_STORAGE_ADDRESS);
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

    return NodeIdStorageRecordIsValid((const node_id_record_t *)NODE_ID_STORAGE_ADDRESS);
}

uint8_t NodeIdStorageClear(void)
{
    FMC_STATUS_T status;

    FMC_Unlock();
    FMC_ClearStatusFlag((uint32_t)FMC_FLAG_OC | (uint32_t)FMC_FLAG_PE | (uint32_t)FMC_FLAG_WPE);
    status = FMC_ErasePage(NODE_ID_STORAGE_ADDRESS);
    FMC_Lock();

    return (status == FMC_STATUS_COMPLETE) ? 1U : 0U;
}
