#include "bootloader_update.h"

#ifdef WITH_BOOTLOADER

#include "ota_protocol.h"
#include "ota_layout.h"
#include "node_id.h"
#include "system_tick.h"
#include "apm32f10x.h"
#include "apm32f10x_can.h"
#include "apm32f10x_fmc.h"
#include <string.h>

/* Abort the receive if no OTA frame arrives for this long. The master sends
 * START shortly after the 0xB2 command and then streams steadily, so a multi-
 * second gap means the session died; bail out and let the app resume. */
#define BU_INACTIVITY_TIMEOUT_MS 8000U
#define BU_BROADCAST_RESP_SLOT_MS 6U

/* ---------------------------------------------------------------- */
/* Flash backend — targets the 16 KB bootloader region (0x08000000). */
/* This is the mirror image of the bootloader's app-region backend:  */
/* here the running app writes the boot pages, which it never         */
/* executes from, so erasing them is safe (cf. calib_storage.c, which */
/* likewise programs flash while running from the app region).        */
/* ---------------------------------------------------------------- */
static int bu_flash_erase(void *ctx)
{
    uint32_t addr;
    int rc = 0;

    (void)ctx;
    FMC_Unlock();
    FMC_ClearStatusFlag((uint32_t)FMC_FLAG_OC | (uint32_t)FMC_FLAG_PE | (uint32_t)FMC_FLAG_WPE);
    for (addr = OTA_FLASH_BASE; addr < OTA_APP_BASE; addr += OTA_FLASH_PAGE)
    {
        if (FMC_ErasePage(addr) != FMC_STATUS_COMPLETE)
        {
            rc = -1;
            break;
        }
    }
    FMC_Lock();
    return rc;
}

static int bu_flash_write(void *ctx, uint32_t offset, const uint8_t *data, uint32_t len)
{
    uint32_t i;
    int rc = 0;

    (void)ctx;
    FMC_Unlock();
    for (i = 0U; i < len; i += 4U)
    {
        uint32_t word = (uint32_t)data[i] | ((uint32_t)data[i + 1U] << 8) |
                        ((uint32_t)data[i + 2U] << 16) | ((uint32_t)data[i + 3U] << 24);
        if (FMC_ProgramWord(OTA_FLASH_BASE + offset + i, word) != FMC_STATUS_COMPLETE)
        {
            rc = -1;
            break;
        }
    }
    FMC_Lock();
    return rc;
}

/* ---------------------------------------------------------------- */
/* CAN plumbing (OTA req 0x7DD -> resp 0x7DE), mirrors the bootloader.*/
/* ---------------------------------------------------------------- */
static void bu_can_send(const uint8_t *data, uint8_t len)
{
    CAN_TxMessage_T tx;
    uint8_t i;

    tx.stdID = OTA_CAN_ID_RESP;
    tx.extID = 0U;
    tx.typeID = CAN_TYPEID_STD;
    tx.remoteTxReq = CAN_RTXR_DATA;
    tx.dataLengthCode = len;
    for (i = 0U; i < len; i++) { tx.data[i] = data[i]; }
    for (; i < 8U; i++) { tx.data[i] = 0U; }
    (void)CAN_TxMessage(CAN1, &tx);
}

static void bu_can_send_ota_resp(const ota_ctx_t *ctx, const uint8_t *data, uint8_t len)
{
    if (len == 0U)
    {
        return;
    }
    if ((ctx->active_node == OTA_NODE_BROADCAST) &&
        ((data[0] == OTA_ST_DONE) || (data[0] == OTA_ST_NAK)))
    {
        SystemTickDelayMs((uint32_t)ctx->my_node * BU_BROADCAST_RESP_SLOT_MS);
    }
    bu_can_send(data, len);
}

/* Returns 1 if an OTA request frame (0x7DD) was received; ignores all other
 * traffic (motor frames, enum probes) so a busy bus does not derail us. */
static int bu_can_recv(uint8_t *data, uint8_t *len)
{
    CAN_RxMessage_T rx;

    if (CAN_ReadStatusFlag(CAN1, CAN_FLAG_F0MP) == RESET)
    {
        return 0;
    }
    CAN_RxMessage(CAN1, CAN_RX_FIFO_0, &rx);
    CAN_ReleaseFIFO(CAN1, CAN_RX_FIFO_0);

    if ((rx.typeID != CAN_TYPEID_STD) || (rx.stdID != OTA_CAN_ID_REQ))
    {
        return 0;
    }
    *len = rx.dataLengthCode;
    if (*len > 8U) { *len = 8U; }
    memcpy(data, rx.data, *len);
    return 1;
}

/* The freshly written bootloader's reset vector must look sane before we hand
 * control to it on reset: initial SP in RAM, reset PC inside the boot region
 * with the Thumb bit set (mirrors the bootloader's own app_is_valid check). */
static int bu_new_bootloader_valid(void)
{
    uint32_t sp = *(volatile uint32_t *)OTA_FLASH_BASE;
    uint32_t pc = *(volatile uint32_t *)(OTA_FLASH_BASE + 4U);

    if ((sp < 0x20000000UL) || (sp > 0x20005000UL)) { return 0; }
    if ((pc < OTA_FLASH_BASE) || (pc >= OTA_APP_BASE)) { return 0; }
    if ((pc & 1UL) == 0UL) { return 0; }   /* Thumb bit must be set */
    return 1;
}

void BootloaderUpdateReceive(void)
{
    static ota_ctx_t ctx;
    ota_flash_io_t io;
    uint32_t deadline;

    io.erase_app = bu_flash_erase;
    io.write = bu_flash_write;
    io.ctx = NULL;
    io.app_capacity = OTA_BOOT_SIZE;    /* image must fit the 16 KB boot region */

    /* my_node = our enumerated id, so per-node START targeting works exactly as
     * in the bootloader (and unlike the bootloader we always know it here). */
    ota_init(&ctx, &io, (uint8_t)NodeIdGet());

    deadline = SystemTickGetMs() + BU_INACTIVITY_TIMEOUT_MS;

    for (;;)
    {
        uint8_t req[8];
        uint8_t rlen = 0U;

        if (bu_can_recv(req, &rlen))
        {
            uint8_t resp[8];
            int jump = 0;
            uint8_t n = ota_handle_frame(&ctx, req, rlen, resp, &jump);

            if (n != 0U) { bu_can_send_ota_resp(&ctx, resp, n); }
            deadline = SystemTickGetMs() + BU_INACTIVITY_TIMEOUT_MS;

            if (jump != 0)
            {
                /* GO arrived after a CRC-verified image. Reboot into the new
                 * bootloader only if its vector table is sane; otherwise leave
                 * the app running so the operator can re-flash a good image. */
                if (bu_new_bootloader_valid() != 0)
                {
                    SystemTickDelayMs(5U);   /* let the GO ACK leave the bus */
                    NVIC_SystemReset();      /* does not return */
                }
                return;
            }
        }
        else if ((int32_t)(SystemTickGetMs() - deadline) >= 0)
        {
            /* Inactivity timeout: return without resetting. If a transfer was
             * in flight the boot region is now partial — the app stays up so
             * the master can retry; the node must NOT be power-cycled until the
             * boot update completes. */
            return;
        }
    }
}

#else  /* !WITH_BOOTLOADER */

/* Standalone image (linked at 0x08000000): there is no separate bootloader to
 * update, so this translation unit is intentionally empty. */
typedef int bootloader_update_translation_unit_not_empty;

#endif /* WITH_BOOTLOADER */
