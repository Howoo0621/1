#include "node_id.h"
#include "app_config.h"

static uint8_t  s_nodeId = NODE_ID_UNSET;
static uint32_t s_uid    = 0U;

/* APM32F103 unique device id: three 32-bit words at 0x1FFFF7E8 (same layout as
 * the STM32F103 it is register-compatible with). Folded with XOR to a single
 * 32-bit value — per-board uniqueness is all the master needs to tell boards
 * apart, not the full 96 bits. */
#define UID_WORD0 (*(volatile const uint32_t *)0x1FFFF7E8UL)
#define UID_WORD1 (*(volatile const uint32_t *)0x1FFFF7ECUL)
#define UID_WORD2 (*(volatile const uint32_t *)0x1FFFF7F0UL)

static uint32_t ReadChipUid(void)
{
    return UID_WORD0 ^ UID_WORD1 ^ UID_WORD2;
}

void NodeIdInit(void)
{
    /* Passive: just read our UID and start UNSET. The master assigns the id
     * over CAN (can_service.c handles ENUM_OFFER / ENUM_ASSIGN). */
    s_uid    = ReadChipUid();
    s_nodeId = NODE_ID_UNSET;
}

uint8_t NodeIdGet(void)
{
    return s_nodeId;
}

void NodeIdSet(uint8_t id)
{
    if ((id >= NODE_ID_MIN) && (id <= NODE_ID_MAX))
    {
        s_nodeId = id;
    }
    else if (id == NODE_ID_UNSET)
    {
        s_nodeId = NODE_ID_UNSET;
    }
}

uint32_t NodeIdGetUid(void)
{
    return s_uid;
}
