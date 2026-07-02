#include "enum_diag_buf.h"
#include "node_id.h"
#include "apm32f10x_usart.h"
#include "system_tick.h"

#include <stdint.h>

#ifdef ENUM_DIAG_BUF
/* ---- Non-blocking ring-buffer variant ---------------------------------
 * Writes log characters into a RAM ring buffer instead of spin-waiting on
 * the UART TXE flag.  The buffer is drained later (EnumDiagFlush) in a
 * safe idle window, so CAN frame processing is never delayed by UART. */

#define DIAG_BUF_SIZE   4096U

static char     s_diagBuf[DIAG_BUF_SIZE];
static uint16_t s_diagWr = 0U;   /* producer index (ISR-free: only main loop) */
static uint16_t s_diagRd = 0U;   /* consumer index */

static void EnumDiagSendChar(char ch)
{
    uint16_t next = (uint16_t)((s_diagWr + 1U) % DIAG_BUF_SIZE);
    if (next != s_diagRd)                 /* not full */
    {
        s_diagBuf[s_diagWr] = ch;
        s_diagWr = next;
    }
    /* silently drop when full (enumeration traffic is low enough that
     * 4 KB easily holds several cycles' worth of diagnostic lines) */
}

void EnumDiagFlush(void)
{
    while (s_diagRd != s_diagWr)
    {
        while (USART_ReadStatusFlag(USART1, USART_FLAG_TXBE) == RESET)
        {
        }
        USART_TxData(USART1, (uint16_t)s_diagBuf[s_diagRd]);
        s_diagRd = (uint16_t)((s_diagRd + 1U) % DIAG_BUF_SIZE);
    }
}

#endif /* ENUM_DIAG_BUF */
