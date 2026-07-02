
#include "enum_diag.h"
#include "node_id.h"
#include "apm32f10x_usart.h"
#include "system_tick.h"

#include <stdint.h>

/* ===================================================================
 *  Lower layer — UART TX primitives (static, internal to this file)
 * =================================================================== */
static void EnumDiagSendChar(char ch)
{
    while (USART_ReadStatusFlag(USART1, USART_FLAG_TXBE) == RESET)
    { 
        
    }
    USART_TxData(USART1, (uint16_t)ch);
}

static void EnumDiagSendString(const char *s)
{
    if (s == NULL)
    {
        return;
    }
    while (*s != '\0')
    {
        EnumDiagSendChar(*s);
        s++;
    }
}

static void EnumDiagSendUint(uint32_t v)
{
    char buf[11];          /* max 10 digits for 32-bit + NUL */
    uint8_t n = 0U;

    if (v == 0U)
    {
        EnumDiagSendChar('0');
        return;
    }
    while (v > 0U && n < sizeof(buf))
    {
        buf[n++] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    while (n > 0U)
    {
        EnumDiagSendChar(buf[--n]);
    }
}

static const char s_hexChars[16] = "0123456789ABCDEF";

static void EnumDiagSendHex32(uint32_t v)
{
    uint8_t i;
    for (i = 0U; i < 8U; i++)
    {
        uint8_t nibble = (uint8_t)((v >> (28U - i * 4U)) & 0xFU);
        EnumDiagSendChar(s_hexChars[nibble]);
    }
}

static void EnumDiagSendLineEnd(void)
{
    EnumDiagSendChar('\r');
    EnumDiagSendChar('\n');
}

/* ===================================================================
 *  Helper — emit the common "[UID=XXXXXXXX] " prefix
 * =================================================================== */

#ifdef ENUM_DIAG
static void EnumDiagPrintHeader(void)
{
    EnumDiagSendChar('[');
    EnumDiagSendChar('t');
    EnumDiagSendChar('=');
    EnumDiagSendHex32(SystemTickGetMs());
    EnumDiagSendString("][UID=");
    EnumDiagSendHex32(NodeIdGetUid());
    EnumDiagSendString("] ");
}

/* ===================================================================
 *  Upper layer — diagnostic log functions
 * =================================================================== */

/* Receive POLL */
void EnumDiagLogPoll(uint8_t myId)
{
    EnumDiagPrintHeader();
    EnumDiagSendString("RX POLL, myId=");
    EnumDiagSendUint(myId);
    if ((myId >= 1U) && (myId <= 6U))
    {
        EnumDiagSendString(", will ACK");
    }
    else
    {
        EnumDiagSendString(", skip (UNSET)");
    }
    EnumDiagSendLineEnd();
}

/* Receive OFFER
 * action: 0 = accept, 1 = already assigned, 2 = invalid id */
void EnumDiagLogOffer(uint8_t offeredId, uint8_t myId, uint8_t action)
{
    EnumDiagPrintHeader();
    EnumDiagSendString("RX OFFER id=");
    EnumDiagSendUint(offeredId);
    EnumDiagSendString(", myId=");
    EnumDiagSendUint(myId);
    EnumDiagSendString(", ");
    switch (action)
    {
    case 0U:
        EnumDiagSendString("accept, ack pending");
        break;
    case 1U:
        EnumDiagSendString("already assigned");
        break;
    default:
        EnumDiagSendString("invalid id");
        break;
    }
    EnumDiagSendLineEnd();
}

/* Receive ASSIGN
 * matched != 0 → target UID matches this board */
void EnumDiagLogAssign(uint8_t newId, uint32_t targetUid, uint8_t matched)
{
    EnumDiagPrintHeader();
    EnumDiagSendString("RX ASSIGN id=");
    EnumDiagSendUint(newId);
    EnumDiagSendString(", target=");
    EnumDiagSendHex32(targetUid);
    EnumDiagSendString(", ");
    if (matched != 0U)
    {
        EnumDiagSendString("match, accept");
    }
    else
    {
        EnumDiagSendString("not for me");
    }
    EnumDiagSendLineEnd();
}

/* Transmit ACK */
void EnumDiagLogAckSent(uint8_t id)
{
    EnumDiagPrintHeader();
    EnumDiagSendString("TX ACK id=");
    EnumDiagSendUint(id);
    EnumDiagSendLineEnd();
}

/* Periodically send CAN status, called every 500ms in the main loop */
// void EnumDiagLogCanStatus(uint32_t tec, uint32_t rec, uint32_t rxCount)
// {
//     EnumDiagPrintHeader();
//     EnumDiagSendString("CAN status: TEC=");
//     EnumDiagSendUint(tec);
//     EnumDiagSendString(" REC=");
//     EnumDiagSendUint(rec);
//     EnumDiagSendString(", rx_count=");
//     EnumDiagSendUint(rxCount);
//     EnumDiagSendLineEnd();
// }

void EnumDiagLogCanError(uint32_t tec, uint32_t rec)
{
    /* Use primitives directly — no PrintHeader() dependency on ENUM_DIAG.
     * The UID prefix is still outputted to enable the log to trace back to the specific board */
    EnumDiagSendChar('[');
    EnumDiagSendString("UID=");
    EnumDiagSendHex32(NodeIdGetUid());
    EnumDiagSendString("] CAN ERR: TEC=");
    EnumDiagSendUint(tec);
    EnumDiagSendString(" REC=");
    EnumDiagSendUint(rec);
    EnumDiagSendString(", resetting CAN controller");
    EnumDiagSendLineEnd();
}

void EnumDiagLogFifoOverrun(void)
{
    EnumDiagPrintHeader();
    EnumDiagSendString("FIFO OVERRUN");
    EnumDiagSendLineEnd();
}

#endif /* ENUM_DIAG */
