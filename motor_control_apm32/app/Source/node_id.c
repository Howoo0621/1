#include "node_id.h"
#include "node_id_storage.h"
#include "can_service.h"
#include "app_config.h"
#include "apm32f10x.h"

static uint8_t s_nodeId = NODE_ID_UNSET;

uint8_t NodeIdGet(void)
{
    return s_nodeId;
}

void NodeIdInit(void)
{
    uint8_t stored;
    uint8_t maxId;
    uint8_t claim;

    /* Already provisioned: reuse the persisted id (survives power cycles). */
    if ((NodeIdStorageLoad(&stored) != 0U) &&
        (stored >= NODE_ID_MIN) && (stored <= NODE_ID_MAX))
    {
        s_nodeId = stored;
        return;
    }

    /* Un-provisioned: claim the next id after the highest one already on the
     * bus. Upstream nodes (powered before us via the PMOS cascade) answer the
     * probe; downstream nodes are not powered yet, so they cannot. */
    maxId = CanServiceProbeForMaxId(NODE_ID_ENUM_WINDOW_MS);

    /* maxId is 0 when no upstream node replied, so claim is always >= 1. */
    claim = (uint8_t)(maxId + 1U);
    if (claim > NODE_ID_MAX)
    {
        claim = NODE_ID_MAX;
    }

    s_nodeId = claim;
    (void)NodeIdStorageSave(claim);
}

void NodeIdResetAndReboot(void)
{
    (void)NodeIdStorageClear();
    NVIC_SystemReset();
}
