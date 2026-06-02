/*
 * bl_main.c — APM32F103CB second-stage CAN bootloader.
 *
 * Lives in the first 16 KB of flash (0x08000000). On reset it decides whether
 * to receive a new application over CAN or hand control to the existing one:
 *
 *   1. If BKP_DR1 holds the OTA magic (the app was told to update) -> stay in
 *      the bootloader and wait for a transfer (the magic is cleared first).
 *   2. Else if the application looks invalid (bad reset vector) -> stay and
 *      wait (recovery: a half-flashed node always comes back here).
 *   3. Else listen ~300 ms for any OTA frame; if none arrives, jump to the app.
 *      (Lets a master initiate recovery even on a healthy node.)
 *
 * The CAN transfer itself is driven by the shared, host-tested state machine
 * in common/ota_protocol.c; this file only supplies the FMC flash backend,
 * CAN plumbing, and the jump.
 *
 * CAN: 50 kbps (reuses BoardCanInit). OTA frames: requests on 0x7DD,
 * responses on 0x7DE. Node id = the persisted daisy-chain id (falls back to
 * MY_MOTOR_ID if none has been enumerated yet).
 */
#include "apm32f10x.h"
#include "apm32f10x_rcm.h"
#include "apm32f10x_gpio.h"
#include "apm32f10x_usart.h"
#include "apm32f10x_can.h"
#include "apm32f10x_fmc.h"
#include "apm32f10x_pmu.h"
#include "apm32f10x_bakpr.h"

#include "board_driver.h"
#include "board_config.h"
#include "app_config.h"        /* MY_MOTOR_ID (fallback id) */
#include "node_id_storage.h"   /* persisted daisy-chain node id */
#include "ota_layout.h"
#include "ota_protocol.h"

#include <string.h>

extern void SystemClockConfig(void);   /* system_apm32f10x.c */

#define BL_LISTEN_WINDOW_MS 300U

/* ---------------------------------------------------------------- */
/* Millisecond time base (polled SysTick, no interrupts)            */
/* ---------------------------------------------------------------- */
static volatile uint32_t s_ms;

static void bl_systick_init(void)
{
    SysTick->LOAD = (SystemCoreClock / 1000U) - 1U;
    SysTick->VAL  = 0U;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    s_ms = 0U;
}

/* Call frequently from the main loop; advances s_ms on each 1 ms wrap. */
static void bl_tick(void)
{
    if ((SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) != 0U)
    {
        s_ms++;
    }
}

static uint32_t bl_millis(void) { return s_ms; }

/* ---------------------------------------------------------------- */
/* Debug UART (USART1 PA9 @ 115200) — boot visibility on the monitor */
/* ---------------------------------------------------------------- */
static void bl_uart_init(void)
{
    GPIO_Config_T gpio;
    USART_Config_T usart;

    RCM_EnableAPB2PeriphClock(RCM_APB2_PERIPH_GPIOA | RCM_APB2_PERIPH_USART1);

    GPIO_ConfigStructInit(&gpio);
    gpio.pin = GPIO_PIN_9;
    gpio.mode = GPIO_MODE_AF_PP;
    gpio.speed = GPIO_SPEED_50MHz;
    GPIO_Config(GPIOA, &gpio);

    USART_ConfigStructInit(&usart);
    usart.baudRate = 115200U;
    usart.wordLength = USART_WORD_LEN_8B;
    usart.stopBits = USART_STOP_BIT_1;
    usart.parity = USART_PARITY_NONE;
    usart.mode = USART_MODE_TX;
    usart.hardwareFlow = USART_HARDWARE_FLOW_NONE;
    USART_Config(USART1, &usart);
    USART_Enable(USART1);
}

static void bl_puts(const char *s)
{
    while (*s != '\0')
    {
        while (USART_ReadStatusFlag(USART1, USART_FLAG_TXBE) == RESET) { }
        USART_TxData(USART1, (uint16_t)*s++);
    }
}

/* ---------------------------------------------------------------- */
/* FMC flash backend for the OTA protocol                            */
/* ---------------------------------------------------------------- */
static int bl_flash_erase(void *ctx)
{
    uint32_t addr;
    int rc = 0;

    (void)ctx;
    FMC_Unlock();
    for (addr = OTA_APP_BASE; addr < OTA_APP_END; addr += OTA_FLASH_PAGE)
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

static int bl_flash_write(void *ctx, uint32_t offset, const uint8_t *data, uint32_t len)
{
    uint32_t i;
    int rc = 0;

    (void)ctx;
    FMC_Unlock();
    for (i = 0U; i < len; i += 4U)
    {
        uint32_t word = (uint32_t)data[i] | ((uint32_t)data[i + 1U] << 8) |
                        ((uint32_t)data[i + 2U] << 16) | ((uint32_t)data[i + 3U] << 24);
        if (FMC_ProgramWord(OTA_APP_BASE + offset + i, word) != FMC_STATUS_COMPLETE)
        {
            rc = -1;
            break;
        }
    }
    FMC_Lock();
    return rc;
}

/* ---------------------------------------------------------------- */
/* CAN plumbing                                                      */
/* ---------------------------------------------------------------- */
static void bl_can_send(const uint8_t *data, uint8_t len)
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

/* Returns 1 if an OTA request frame was received (motor frames ignored). */
static int bl_can_recv(uint8_t *data, uint8_t *len)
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

/* ---------------------------------------------------------------- */
/* Application validity + jump                                       */
/* ---------------------------------------------------------------- */
static int app_is_valid(void)
{
    uint32_t sp = *(volatile uint32_t *)OTA_APP_BASE;
    uint32_t pc = *(volatile uint32_t *)(OTA_APP_BASE + 4U);

    if ((sp < 0x20000000UL) || (sp > 0x20005000UL)) { return 0; }
    if ((pc < OTA_APP_BASE) || (pc >= OTA_APP_END)) { return 0; }
    if ((pc & 1UL) == 0UL) { return 0; }   /* Thumb bit must be set */
    return 1;
}

static void jump_to_app(void)
{
    uint32_t sp = *(volatile uint32_t *)OTA_APP_BASE;
    uint32_t pc = *(volatile uint32_t *)(OTA_APP_BASE + 4U);
    void (*app_entry)(void) = (void (*)(void))pc;
    uint32_t i;

    bl_puts("BL: jump app\r\n");

    /* Quiesce everything we touched so the app starts from a clean slate. */
    __disable_irq();
    CAN_Reset(CAN1);
    SysTick->CTRL = 0U;
    SysTick->LOAD = 0U;
    SysTick->VAL  = 0U;
    for (i = 0U; i < 8U; i++)
    {
        NVIC->ICER[i] = 0xFFFFFFFFUL;   /* disable all IRQs   */
        NVIC->ICPR[i] = 0xFFFFFFFFUL;   /* clear all pending  */
    }

    SCB->VTOR = OTA_APP_BASE;
    __set_MSP(sp);
    __enable_irq();
    app_entry();

    for (;;) { }   /* never returns */
}

/* ---------------------------------------------------------------- */
/* BKP "stay in bootloader" flag                                     */
/* ---------------------------------------------------------------- */
static int bkp_force_update_and_clear(void)
{
    int force;

    RCM_EnableAPB1PeriphClock(RCM_APB1_PERIPH_PMU | RCM_APB1_PERIPH_BAKR);
    PMU_EnableBackupAccess();

    force = (BAKPR_ReadBackupRegister(BAKPR_DATA1) == OTA_BKP_MAGIC) ? 1 : 0;
    if (force)
    {
        BAKPR_ConfigBackupRegister(BAKPR_DATA1, 0x0000u);   /* consume it */
    }
    return force;
}

/* ---------------------------------------------------------------- */
int main(void)
{
    static ota_ctx_t ctx;
    ota_flash_io_t io;
    int force;
    int valid;
    int auto_jump;
    int engaged = 0;
    uint32_t deadline;
    uint32_t led_next = 0U;
    uint8_t led_on = 0U;

    SystemClockConfig();
    bl_systick_init();
    BoardGpioInit();      /* CAN pins + LED + drv pins (harmless here) */
    BoardCanInit();       /* 50 kbps, accept-all filter -> FIFO0       */
    bl_uart_init();
    bl_puts("\r\nBL v1 (CAN OTA)\r\n");

    force = bkp_force_update_and_clear();
    valid = app_is_valid();
    auto_jump = (!force && valid);

    if (force)      { bl_puts("BL: forced by app\r\n"); }
    else if (valid) { bl_puts("BL: app valid, listening\r\n"); }
    else            { bl_puts("BL: no valid app, waiting for OTA\r\n"); }

    io.erase_app = bl_flash_erase;
    io.write = bl_flash_write;
    io.ctx = NULL;
    io.app_capacity = OTA_APP_CAPACITY;

    /* Use the persisted daisy-chain id so per-node OTA targeting matches the
     * running application; fall back to the default for an un-enumerated board
     * (broadcast OTA still reaches it regardless). */
    uint8_t my_node;
    if (NodeIdStorageLoad(&my_node) == 0U)
    {
        my_node = (uint8_t)MY_MOTOR_ID;
    }
    ota_init(&ctx, &io, my_node);

    deadline = bl_millis() + BL_LISTEN_WINDOW_MS;

    for (;;)
    {
        uint8_t req[8];
        uint8_t rlen = 0U;

        bl_tick();

        if (bl_can_recv(req, &rlen))
        {
            uint8_t resp[8];
            int jump = 0;
            uint8_t n = ota_handle_frame(&ctx, req, rlen, resp, &jump);

            engaged = 1;            /* committed to OTA; never auto-jump now */
            if (n != 0U) { bl_can_send(resp, n); }
            if (jump != 0) { jump_to_app(); }
        }
        else if (auto_jump && !engaged && (bl_millis() >= deadline))
        {
            jump_to_app();
        }

        /* Heartbeat: fast blink = in bootloader. */
        if (bl_millis() >= led_next)
        {
            led_next = bl_millis() + 100U;
            led_on ^= 1U;
            if (led_on) { GPIO_SetBit(GPIOB, BOARD_LED_PIN); }
            else        { GPIO_ResetBit(GPIOB, BOARD_LED_PIN); }
        }
    }
}
