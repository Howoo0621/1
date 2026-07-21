/*
 * ota_protocol.h — firmware-over-CAN bootloader protocol (HAL-independent).
 *
 * One pure-C state machine drives the receive side. It is compiled into:
 *   - the APM32 second-stage bootloader (flash backend = FMC), and
 *   - the host unit test (flash backend = RAM buffer),
 * so the wire protocol is exercised in software without hardware.
 *
 * The matching transmit side lives in the ESP32 master (ble_esp32) and
 * the host flashing tool (tools/ota_flash.py).
 *
 * Flash layout assumed on the APM32F103CB (128 KB):
 *   0x08000000  bootloader   (16 KB, this protocol's receiver)
 *   0x08004000  active app   (54 KB, currently booted image)
 *   0x08011800  staging app  (54 KB, image transferred over CAN)
 *   0x0801F000  OTA metadata (3 KB, commit record)
 *   0x0801FC00  calibration  (last 1 KB page, preserved across updates)
 */
#ifndef OTA_PROTOCOL_H
#define OTA_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CAN identifiers — chosen well clear of the motor protocol
 * (0x000 commands, 0x001-0x006 feedback, 0x100+id events). */
#define OTA_CAN_ID_REQ   0x7DDu   /* master -> slave: control + data frames */
#define OTA_CAN_ID_RESP  0x7DEu   /* slave  -> master: ack / nak / pong      */

/* Request opcodes — frame byte[0], master -> slave. */
#define OTA_OP_START 0xA0u  /* [1]=node [2..5]=size; v2 broadcast [6]=ack id  */
#define OTA_OP_DATA  0xA1u  /* [1]=seq8 [2..7]=1..6 payload bytes             */
#define OTA_OP_END   0xA2u  /* [1..4]=crc32 LE32 over the image bytes         */
#define OTA_OP_GO    0xA3u  /* commit + jump to application                   */
#define OTA_OP_PING  0xA4u  /* [1]=node : "are you in the bootloader?"        */

/* Response status — frame byte[0], slave -> master. */
#define OTA_ST_ACK   0x50u  /* [1]=acked op  [2]=next expected seq            */
#define OTA_ST_NAK   0x51u  /* [1]=op [2]=err [3]=expected seq [4]=node if v2 */
#define OTA_ST_PONG  0x52u  /* [1]=node or 0xFF [2]=bl version [3]=state       */
#define OTA_ST_DONE  0x53u  /* [1]=node; image verified and committed          */

/* NAK error codes (resp byte[2]). */
#define OTA_ERR_SEQ      1u  /* unexpected sequence number                    */
#define OTA_ERR_FLASH    2u  /* erase / program failure                       */
#define OTA_ERR_SIZE     3u  /* image larger than the app region, or short    */
#define OTA_ERR_CRC      4u  /* final CRC mismatch                            */
#define OTA_ERR_STATE    5u  /* opcode invalid in the current state           */

#define OTA_BL_VERSION   3u
#define OTA_NODE_BROADCAST 0xFFu

/*
 * Flash backend the protocol drives. The protocol always calls write() with a
 * word-aligned offset and a length that is a multiple of 4 (it buffers and
 * pads partial tails internally), so backends only handle 32-bit words.
 */
typedef struct {
    int (*erase_app)(void *ctx);                                   /* 0 = ok */
    int (*write)(void *ctx, uint32_t offset, const uint8_t *data, uint32_t len);
    void *ctx;
    uint32_t app_capacity;   /* max image size (bytes) the app region holds   */
} ota_flash_io_t;

typedef enum {
    OTA_STATE_IDLE = 0,  /* listening for START                              */
    OTA_STATE_RECV,      /* app region erased, receiving DATA                */
    OTA_STATE_DONE,      /* END verified ok, ready to GO                     */
    OTA_STATE_ERROR
} ota_state_t;

typedef struct {
    ota_flash_io_t io;
    uint8_t   my_node;
    uint8_t   active_node; /* node from START; 0xFF keeps broadcast replies identical */
    uint8_t   ack_leader;  /* v2 broadcast: only this node ACKs successful frames */
    ota_state_t state;
    uint32_t  img_size;   /* announced by START                             */
    uint32_t  recv;       /* image bytes accepted so far                    */
    uint8_t   exp_seq;    /* next expected DATA seq (rolling 8-bit)          */
    uint32_t  crc;        /* running CRC32 over accepted image bytes         */
    uint8_t   wbuf[4];    /* word-assembly buffer                           */
    uint8_t   wlen;       /* valid bytes pending in wbuf                     */
    uint32_t  woff;       /* flash byte offset (from app base) of next word  */
} ota_ctx_t;

/* CRC-32: poly 0xEDB88320, init 0xFFFFFFFF, final XOR 0xFFFFFFFF — identical
 * to the calibration-storage CRC and to the master / host tool. */
uint32_t ota_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len);
static inline uint32_t ota_crc32_init(void)            { return 0xFFFFFFFFu; }
static inline uint32_t ota_crc32_final(uint32_t crc)   { return ~crc; }

void ota_init(ota_ctx_t *c, const ota_flash_io_t *io, uint8_t my_node);

/*
 * Feed one received request frame (req[0..req_len-1]). Up to 8 response bytes
 * are written to resp[]; the return value is the response length (0 = stay
 * silent). *jump is set to 1 when the caller should hand control to the
 * application (after a successful GO).
 */
uint8_t ota_handle_frame(ota_ctx_t *c, const uint8_t *req, uint8_t req_len,
                         uint8_t *resp, int *jump);

#ifdef __cplusplus
}
#endif

#endif /* OTA_PROTOCOL_H */
