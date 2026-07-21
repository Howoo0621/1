#include "ota.h"
#include "app_config.h"
#include "hal_uart.h"
#include "hal_can.h"
#include "hal_system.h"
#include "hal_ble.h"
#include "ble_message.h"
#include "enum_manager.h"
#include "gateway.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>

/* ------------------------------------------------------------------ */
/* CAN OTA protocol — MUST match motor_control_apm32/common/ota_protocol.h */
/* ------------------------------------------------------------------ */
#define OTA_CAN_ID_REQ   0x7DDu
#define OTA_CAN_ID_RESP  0x7DEu

#define OTA_OP_START 0xA0u
#define OTA_OP_DATA  0xA1u
#define OTA_OP_END   0xA2u
#define OTA_OP_GO    0xA3u
#define OTA_OP_PING  0xA4u

#define OTA_ST_ACK   0x50u
#define OTA_ST_NAK   0x51u
#define OTA_ST_PONG  0x52u
#define OTA_ST_DONE  0x53u

#define OTA_NODE_MIN        1u
#define OTA_NODE_MAX        6u
#define OTA_NODE_BROADCAST  0xFFu
#define OTA_BL_VERSION_BCAST_ACK_LEADER 2u
#define CAN_CONFIG_BROADCAST_TARGET 0x00u
#define OTA_BROADCAST_BOOT_WAIT_MS     8000u
#define OTA_BROADCAST_REBOOT_REPEATS      3u
#define OTA_BROADCAST_REBOOT_GAP_MS     120u
#define OTA_BROADCAST_START_REPEATS       3u
#define OTA_BROADCAST_START_ACK_MS     1200u
#define OTA_BROADCAST_START_SETTLE_MS   800u
#define OTA_BROADCAST_GO_RETRIES          5u
#define OTA_BROADCAST_GO_BURST            3u
#define OTA_BROADCAST_GO_GAP_MS          80u
#define OTA_BROADCAST_GO_PING_MS         90u

/* CONFIG ext-cmd that reboots a running app into its bootloader. Must match
 * CAN_CONFIG_CMD_REBOOT_BOOTLOADER in the slave's app_config.h. */
#define CAN_CONFIG_CMD_REBOOT_BOOTLOADER 0xB0u
/* CONFIG ext-cmd that puts a running app into "receive a new bootloader over
 * CAN" mode so it flashes its own 16 KB boot region (the bootloader cannot
 * rewrite itself). Must match CAN_CONFIG_CMD_UPDATE_BOOTLOADER in the slave. */
#define CAN_CONFIG_CMD_UPDATE_BOOTLOADER 0xB2u
/* MASTER_CAN_ID comes from app_config.h (the gateway/broadcast CAN id). */

/* ------------------------------------------------------------------ */
/* XMODEM control characters                                           */
/* ------------------------------------------------------------------ */
#define X_SOH 0x01u   /* 128-byte packet  */
#define X_STX 0x02u   /* 1024-byte packet */
#define X_EOT 0x04u
#define X_ACK 0x06u
#define X_NAK 0x15u
#define X_CAN 0x18u
#define X_CRC 0x43u   /* 'C' : request 16-bit CRC mode */

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */
/* Set for the entire OTA transaction (bootloader entry → erase → XMODEM → GO).
 * While true, the diag task and main loop must stay off the host UART (or they
 * corrupt the XMODEM byte stream) and off the CAN RX queue (or they steal the
 * bootloader's response frames). Volatile: read from other FreeRTOS tasks. */
static volatile bool s_ota_active = false;

typedef enum {
    OTA_INJECT_NONE = 0,
    OTA_INJECT_DROP_DATA,
    OTA_INJECT_DROP_ACK
} ota_inject_mode_t;

static ota_inject_mode_t s_inject_mode = OTA_INJECT_NONE;
static uint8_t s_inject_seq = 0;
static uint8_t s_ota_expected_mask = 0;
static uint8_t s_ota_done_mask = 0;
static uint8_t s_ota_ack_leader = 0;
static bool s_ota_broadcast_mode = false;

bool ota_is_active(void)
{
    return s_ota_active;
}

static void ble_only(const char *msg)
{
    /* Progress during XMODEM: BLE only, never the (binary) host UART. */
    hal_ble_send((const uint8_t *)msg, strlen(msg));
}

static void ble_only_fmt(const char *fmt, ...)
{
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ble_only(buf);
}

static uint16_t crc16_ccitt(const uint8_t *data, int len)
{
    uint16_t crc = 0;
    for (int i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static void can_send_req(const uint8_t *data, uint8_t len)
{
    hal_can_send(OTA_CAN_ID_REQ, data, len, 20);
}

static bool ota_inject_should_fire(ota_inject_mode_t mode, uint8_t seq)
{
    if (s_inject_mode == mode && s_inject_seq == seq) {
        s_inject_mode = OTA_INJECT_NONE;
        return true;
    }
    return false;
}

static bool ota_node_is_single(unsigned node)
{
    return node >= OTA_NODE_MIN && node <= OTA_NODE_MAX;
}

static bool ota_node_is_app_target(unsigned node)
{
    return ota_node_is_single(node) || node == OTA_NODE_BROADCAST;
}

static bool ota_node_is_broadcast(uint8_t node)
{
    return node == OTA_NODE_BROADCAST;
}

static uint8_t ota_config_target_for_app_ota(uint8_t node)
{
    return ota_node_is_broadcast(node) ? CAN_CONFIG_BROADCAST_TARGET : node;
}

/* Wait for a slave response frame (id 0x7DE) for up to timeout_ms.
 * Returns the response length (>0) and fills resp[8], or 0 on timeout. */
static int can_wait_resp(uint8_t *resp, uint32_t timeout_ms)
{
    uint32_t deadline = hal_system_get_tick_ms() + timeout_ms;
    while ((int32_t)(deadline - hal_system_get_tick_ms()) > 0) {
        uint32_t id; uint8_t len; uint8_t buf[8];
        if (hal_can_receive(&id, buf, &len, 10)) {
            if (id == OTA_CAN_ID_RESP && len >= 1) {
                memcpy(resp, buf, len);
                return len;
            }
            /* ignore unrelated traffic */
        }
    }
    return 0;
}

static bool wait_for_ack(uint8_t op, uint8_t next_seq, uint32_t timeout_ms)
{
    uint32_t deadline = hal_system_get_tick_ms() + timeout_ms;
    while ((int32_t)(deadline - hal_system_get_tick_ms()) > 0) {
        uint8_t resp[8];
        int n = can_wait_resp(resp, 50);
        if (n >= 3 && resp[0] == OTA_ST_ACK && resp[1] == op && resp[2] == next_seq) {
            return true;
        }
        if (n >= 2 && resp[0] == OTA_ST_NAK && resp[1] == op) {
            return false;
        }
    }
    return false;
}

static bool wait_for_broadcast_ack(uint8_t op, uint8_t next_seq, uint32_t timeout_ms)
{
    uint32_t deadline = hal_system_get_tick_ms() + timeout_ms;
    while ((int32_t)(deadline - hal_system_get_tick_ms()) > 0) {
        uint8_t resp[8];
        int n = can_wait_resp(resp, 50);
        if (n >= 3 && resp[0] == OTA_ST_ACK && resp[1] == op && resp[2] == next_seq) {
            return true;
        }
        if (n >= 2 && resp[0] == OTA_ST_NAK && resp[1] == op) {
            uint8_t node = (n >= 5) ? resp[4] : 0;
            ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"nak\",\"op\":%u,\"err\":%u,\"node\":%u}\n",
                         (unsigned)op, (unsigned)((n >= 3) ? resp[2] : 0), (unsigned)node);
            return false;
        }
    }
    return false;
}

static int wait_for_done(uint32_t timeout_ms)
{
    uint32_t deadline = hal_system_get_tick_ms() + timeout_ms;
    while ((int32_t)(deadline - hal_system_get_tick_ms()) > 0) {
        uint8_t resp[8];
        int n = can_wait_resp(resp, 50);
        if (n >= 1 && resp[0] == OTA_ST_DONE) {
            return 1;
        }
        if (n >= 2 && resp[0] == OTA_ST_NAK && resp[1] == OTA_OP_END) {
            return -1;
        }
    }
    return 0;
}

static int wait_for_broadcast_done(uint8_t expected_mask, uint32_t timeout_ms)
{
    uint8_t seen = s_ota_done_mask;
    uint32_t deadline = hal_system_get_tick_ms() + timeout_ms;

    while ((expected_mask & (uint8_t)~seen) != 0u &&
           (int32_t)(deadline - hal_system_get_tick_ms()) > 0) {
        uint8_t resp[8];
        int n = can_wait_resp(resp, 50);
        if (n >= 2 && resp[0] == OTA_ST_DONE &&
            resp[1] >= OTA_NODE_MIN && resp[1] <= OTA_NODE_MAX) {
            seen |= (uint8_t)(1u << (resp[1] - 1u));
            s_ota_done_mask = seen;
            ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"done_seen\",\"mask\":%u}\n",
                         (unsigned)seen);
        }
        if (n >= 2 && resp[0] == OTA_ST_NAK && resp[1] == OTA_OP_END) {
            uint8_t node = (n >= 5) ? resp[4] : 0;
            ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"end_nak\",\"err\":%u,\"node\":%u}\n",
                         (unsigned)((n >= 3) ? resp[2] : 0), (unsigned)node);
            return -1;
        }
    }

    if ((expected_mask & (uint8_t)~seen) == 0u) {
        return 1;
    }

    ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"done_missing\",\"expected\":%u,\"seen\":%u}\n",
                 (unsigned)expected_mask, (unsigned)seen);
    return 0;
}

/* ------------------------------------------------------------------ */
/* CAN bootloader transactions                                         */
/* ------------------------------------------------------------------ */

/* Reboot the running app on `node` into its bootloader (CONFIG ext 0xB0). */
static void reboot_target(uint8_t node)
{
    uint8_t f[8] = {0};
    f[0] = 0x02;                              /* CAN_CMD_CONFIG */
    f[1] = ota_config_target_for_app_ota(node);
    f[4] = CAN_CONFIG_CMD_REBOOT_BOOTLOADER;
    hal_can_send(MASTER_CAN_ID, f, 8, 20);
}

static void reboot_target_robust(uint8_t node)
{
    unsigned repeats = ota_node_is_broadcast(node) ? OTA_BROADCAST_REBOOT_REPEATS : 1u;

    for (unsigned i = 0; i < repeats; i++) {
        reboot_target(node);
        if (i + 1u < repeats) {
            hal_delay_ms(OTA_BROADCAST_REBOOT_GAP_MS);
        }
    }
}

/* Put the running app on `node` into bootloader-receive mode (CONFIG ext 0xB2)
 * so it flashes its own boot region. Unlike reboot_target the node does NOT
 * reset — it stays in the app and answers OTA frames (PING/PONG, START/...) the
 * same way the bootloader does, but writes 0x08000000 instead of the app. */
static void enter_app_bootloader_update(uint8_t node)
{
    uint8_t f[8] = {0};
    f[0] = 0x02;                              /* CAN_CMD_CONFIG */
    f[1] = node;
    f[4] = CAN_CONFIG_CMD_UPDATE_BOOTLOADER;
    hal_can_send(MASTER_CAN_ID, f, 8, 20);
}

/* Poll PING until the target answers PONG (it is in the bootloader). */
static bool wait_for_bootloader(uint8_t node, uint32_t timeout_ms)
{
    uint32_t deadline = hal_system_get_tick_ms() + timeout_ms;
    while ((int32_t)(deadline - hal_system_get_tick_ms()) > 0) {
        uint8_t ping[2] = { OTA_OP_PING, node };
        can_send_req(ping, 2);
        uint8_t resp[8];
        int n = can_wait_resp(resp, 150);
        if (n >= 2 && resp[0] == OTA_ST_PONG &&
            (ota_node_is_broadcast(node) || resp[1] == node)) {
            return true;
        }
    }
    return false;
}

static bool wait_for_bootloader_mask(uint8_t mask, uint32_t timeout_ms,
                                     uint8_t *leader_out)
{
    uint8_t seen = 0;
    uint8_t v2_seen = 0;
    uint8_t leader = 0;
    uint32_t deadline = hal_system_get_tick_ms() + timeout_ms;

    while ((mask & (uint8_t)~seen) != 0u &&
           (int32_t)(deadline - hal_system_get_tick_ms()) > 0) {
        for (uint8_t id = OTA_NODE_MIN; id <= OTA_NODE_MAX; id++) {
            uint8_t bit = (uint8_t)(1u << (id - 1u));
            if ((mask & bit) == 0u || (seen & bit) != 0u) {
                continue;
            }

            uint8_t ping[2] = { OTA_OP_PING, id };
            can_send_req(ping, 2);

            uint8_t resp[8];
            int n = can_wait_resp(resp, 120);
            if (n >= 2 && resp[0] == OTA_ST_PONG &&
                resp[1] >= OTA_NODE_MIN && resp[1] <= OTA_NODE_MAX) {
                uint8_t pong_node = resp[1];
                uint8_t bl_version = (n >= 3) ? resp[2] : 0;
                uint8_t pong_bit = (uint8_t)(1u << (pong_node - 1u));
                seen |= pong_bit;
                if (bl_version >= OTA_BL_VERSION_BCAST_ACK_LEADER) {
                    v2_seen |= pong_bit;
                    if (leader == 0u || pong_node < leader) {
                        leader = pong_node;
                    }
                }
                ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"boot_seen\",\"mask\":%u}\n",
                             (unsigned)seen);
            }
        }
    }

    if ((mask & (uint8_t)~seen) != 0u) {
        return false;
    }
    if ((mask & (uint8_t)~v2_seen) != 0u) {
        ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"error\",\"msg\":\"broadcast OTA needs bootloader v2 on all nodes\",\"expected\":%u,\"v2_seen\":%u}\n",
                     (unsigned)mask, (unsigned)v2_seen);
        return false;
    }
    if (leader_out != NULL) {
        *leader_out = leader;
    }
    return leader != 0u;
}

static bool scan_bootloader_mask(uint32_t timeout_ms, uint8_t *mask_out,
                                 uint8_t *leader_out)
{
    uint8_t seen = 0;
    uint8_t v2_seen = 0;
    uint8_t leader = 0;
    uint32_t deadline = hal_system_get_tick_ms() + timeout_ms;

    while (seen != 0x3Fu &&
           (int32_t)(deadline - hal_system_get_tick_ms()) > 0) {
        for (uint8_t id = OTA_NODE_MIN; id <= OTA_NODE_MAX; id++) {
            uint8_t bit = (uint8_t)(1u << (id - 1u));
            if ((seen & bit) != 0u) {
                continue;
            }

            uint8_t ping[2] = { OTA_OP_PING, id };
            can_send_req(ping, 2);

            uint8_t resp[8];
            int n = can_wait_resp(resp, 120);
            if (n >= 2 && resp[0] == OTA_ST_PONG &&
                resp[1] >= OTA_NODE_MIN && resp[1] <= OTA_NODE_MAX) {
                uint8_t pong_node = resp[1];
                uint8_t bl_version = (n >= 3) ? resp[2] : 0;
                uint8_t pong_bit = (uint8_t)(1u << (pong_node - 1u));
                seen |= pong_bit;
                if (bl_version >= OTA_BL_VERSION_BCAST_ACK_LEADER) {
                    v2_seen |= pong_bit;
                    if (leader == 0u || pong_node < leader) {
                        leader = pong_node;
                    }
                }
                ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"boot_scan\",\"mask\":%u,\"v2\":%u}\n",
                             (unsigned)seen, (unsigned)v2_seen);
            }
        }
    }

    if (mask_out != NULL) {
        *mask_out = seen;
    }
    if (leader_out != NULL) {
        *leader_out = leader;
    }
    if (seen == 0u) {
        return false;
    }
    if ((seen & (uint8_t)~v2_seen) != 0u) {
        ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"error\",\"msg\":\"broadcast OTA needs bootloader v2 on scanned nodes\",\"seen\":%u,\"v2_seen\":%u}\n",
                     (unsigned)seen, (unsigned)v2_seen);
        return false;
    }
    return leader != 0u;
}

/* START: announce image size, erase remote app region. Retried. */
static bool ota_start(uint8_t node, uint32_t size)
{
    int retries = ota_node_is_broadcast(node) ? OTA_BROADCAST_START_REPEATS : 5;
    uint32_t ack_timeout = ota_node_is_broadcast(node) ? OTA_BROADCAST_START_ACK_MS : 1000u;

    for (int retry = 0; retry < retries; retry++) {
        uint8_t f[7] = { OTA_OP_START, node,
                         (uint8_t)size, (uint8_t)(size >> 8),
                         (uint8_t)(size >> 16), (uint8_t)(size >> 24),
                         s_ota_ack_leader };
        uint8_t len = ota_node_is_broadcast(node) ? 7u : 6u;
        can_send_req(f, len);
        bool acked = ota_node_is_broadcast(node)
                     ? wait_for_broadcast_ack(OTA_OP_START, 0u, ack_timeout)
                     : wait_for_ack(OTA_OP_START, 0u, ack_timeout);
        if (acked) {
            if (ota_node_is_broadcast(node)) {
                hal_delay_ms(OTA_BROADCAST_START_SETTLE_MS);
            }
            return true;
        }
    }

    return false;
}

/* Send one DATA frame (up to 6 bytes) and wait for its ACK; stop-and-wait
 * with retransmission on NAK/timeout. Returns true on ACK. */
static bool ota_data(uint8_t seq, const uint8_t *data, uint8_t n)
{
    for (int retry = 0; retry < 8; retry++) {
        uint8_t f[8];
        f[0] = OTA_OP_DATA;
        f[1] = seq;
        memcpy(&f[2], data, n);

        if (ota_inject_should_fire(OTA_INJECT_DROP_DATA, seq)) {
            (void)wait_for_ack(OTA_OP_DATA, (uint8_t)(seq + 1u), 300);
            continue;
        }

        can_send_req(f, (uint8_t)(2 + n));

        if (ota_inject_should_fire(OTA_INJECT_DROP_ACK, seq)) {
            (void)wait_for_ack(OTA_OP_DATA, (uint8_t)(seq + 1u), 300);
            continue;
        }

        bool acked = s_ota_broadcast_mode
                     ? wait_for_broadcast_ack(OTA_OP_DATA, (uint8_t)(seq + 1u), 300)
                     : wait_for_ack(OTA_OP_DATA, (uint8_t)(seq + 1u), 300);
        if (acked) {
            return true;
        }
        /* NAK or timeout: resend. */
    }
    return false;
}

#if 0
static bool ota_end(uint32_t crc32)
{
    for (int retry = 0; retry < 5; retry++) {
        uint8_t f[5] = { OTA_OP_END,
                         (uint8_t)crc32, (uint8_t)(crc32 >> 8),
                         (uint8_t)(crc32 >> 16), (uint8_t)(crc32 >> 24) };
        can_send_req(f, 5);
        uint8_t resp[8];
        int n = can_wait_resp(resp, 1000);
        if (n >= 1 && resp[0] == OTA_ST_DONE) {
            return true;
        }
        if (n >= 1 && resp[0] == OTA_ST_NAK) {
            return false;                /* CRC/size mismatch — do not retry */
        }
    }
    return false;
}

#endif

static bool ota_end_strict(uint32_t crc32)
{
    for (int retry = 0; retry < 5; retry++) {
        uint8_t f[5] = { OTA_OP_END,
                         (uint8_t)crc32, (uint8_t)(crc32 >> 8),
                         (uint8_t)(crc32 >> 16), (uint8_t)(crc32 >> 24) };
        can_send_req(f, 5);
        int r = s_ota_broadcast_mode
              ? wait_for_broadcast_done(s_ota_expected_mask, 1600)
              : wait_for_done(1000);
        if (r > 0) {
            return true;
        }
        if (r < 0) {
            return false;
        }
    }
    return false;
}

static void ota_go(void)
{
    uint8_t f[1] = { OTA_OP_GO };
    can_send_req(f, 1);
}

static uint8_t ping_bootloader_mask(uint8_t expected_mask)
{
    uint8_t seen = 0;

    for (uint8_t id = OTA_NODE_MIN; id <= OTA_NODE_MAX; id++) {
        uint8_t bit = (uint8_t)(1u << (id - 1u));
        if ((expected_mask & bit) == 0u) {
            continue;
        }

        uint8_t ping[2] = { OTA_OP_PING, id };
        can_send_req(ping, 2);

        uint32_t deadline = hal_system_get_tick_ms() + OTA_BROADCAST_GO_PING_MS;
        while ((int32_t)(deadline - hal_system_get_tick_ms()) > 0) {
            uint8_t resp[8];
            int n = can_wait_resp(resp, 15);
            if (n >= 2 && resp[0] == OTA_ST_PONG && resp[1] == id) {
                seen |= bit;
                break;
            }
        }
    }

    return seen;
}

static bool ota_go_broadcast(uint8_t expected_mask, uint8_t *remaining_out)
{
    uint8_t remaining = expected_mask;

    for (unsigned retry = 0; retry < OTA_BROADCAST_GO_RETRIES; retry++) {
        for (unsigned burst = 0; burst < OTA_BROADCAST_GO_BURST; burst++) {
            ota_go();
            hal_delay_ms(OTA_BROADCAST_GO_GAP_MS);
        }

        remaining = ping_bootloader_mask(expected_mask);
        ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"go_check\",\"remaining\":%u}\n",
                     (unsigned)remaining);
        if (remaining == 0u) {
            if (remaining_out != NULL) {
                *remaining_out = 0u;
            }
            return true;
        }
    }

    if (remaining_out != NULL) {
        *remaining_out = remaining;
    }
    return false;
}

/* Forward `n` image bytes over CAN as 6-byte DATA frames. *seq rolls.
 * Returns true on success. */
static bool forward_image_bytes(const uint8_t *buf, uint32_t n, uint8_t *seq)
{
    uint32_t off = 0;
    while (off < n) {
        uint8_t chunk = (n - off >= 6) ? 6 : (uint8_t)(n - off);
        if (!ota_data(*seq, &buf[off], chunk)) {
            return false;
        }
        (*seq)++;
        off += chunk;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* XMODEM-1K receiver (host -> master), streaming to CAN as it arrives  */
/* ------------------------------------------------------------------ */
static int x_getc(uint32_t timeout_ms)
{
    uint8_t b;
    if (hal_uart_read(&b, 1, timeout_ms) == 1) {
        return (int)b;
    }
    return -1;
}

static void x_putc(uint8_t c)
{
    hal_uart_write(&c, 1);
}

/*
 * Receive the image via XMODEM-1K and stream it to the slave bootloader,
 * clamping the forwarded byte count to `size` (XMODEM pads the last packet).
 * Returns true on a clean EOT after exactly `size` bytes were forwarded.
 */
static bool xmodem_receive_and_forward(uint32_t size, uint8_t *seq)
{
    uint8_t pkt[1024];
    uint32_t forwarded = 0;
    uint8_t expected_block = 1;
    int crc_mode_tries = 0;

    /* Drain any stale RX. */
    { uint8_t junk[64]; while (hal_uart_read(junk, sizeof(junk), 0) > 0) {} }

    /* Kick off CRC mode by sending 'C'; resend until the first packet. */
    x_putc(X_CRC);

    for (;;) {
        int c = x_getc(2000);
        if (c < 0) {
            if (++crc_mode_tries > 10) { return false; }
            x_putc(forwarded == 0 ? X_CRC : X_NAK);
            continue;
        }

        if (c == X_EOT) {
            x_putc(X_ACK);
            return (forwarded == size);
        }
        if (c == X_CAN) {
            return false;                       /* sender aborted */
        }
        if (c != X_SOH && c != X_STX) {
            continue;                           /* noise; keep waiting */
        }

        int data_len = (c == X_STX) ? 1024 : 128;

        int blk = x_getc(1000);
        int nblk = x_getc(1000);
        if (blk < 0 || nblk < 0 || ((blk + nblk) & 0xFF) != 0xFF) {
            x_putc(X_NAK);
            continue;
        }
        int got = 0;
        while (got < data_len) {
            int r = hal_uart_read(&pkt[got], data_len - got, 1000);
            if (r <= 0) { break; }
            got += r;
        }
        int ch = x_getc(1000);
        int cl = x_getc(1000);
        if (got != data_len || ch < 0 || cl < 0) { x_putc(X_NAK); continue; }

        uint16_t want = (uint16_t)((ch << 8) | cl);
        if (crc16_ccitt(pkt, data_len) != want) { x_putc(X_NAK); continue; }

        if ((uint8_t)blk == (uint8_t)(expected_block - 1)) {
            x_putc(X_ACK);                       /* duplicate: re-ACK, skip */
            continue;
        }
        if ((uint8_t)blk != expected_block) {
            x_putc(X_CAN); x_putc(X_CAN);        /* desync: abort */
            return false;
        }

        /* Forward this packet's image bytes (clamped to the announced size). */
        uint32_t take = data_len;
        if (forwarded + take > size) { take = size - forwarded; }
        if (take > 0) {
            if (!forward_image_bytes(pkt, take, seq)) {
                x_putc(X_CAN); x_putc(X_CAN);
                return false;                    /* CAN side failed */
            }
            forwarded += take;
        }

        x_putc(X_ACK);
        expected_block++;

        if ((expected_block & 0x07u) == 0u) {
            char p[48];
            snprintf(p, sizeof(p), "{\"ota\":\"progress\",\"sent\":%lu}\n",
                     (unsigned long)forwarded);
            ble_only(p);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Command entry                                                       */
/* ------------------------------------------------------------------ */
bool ota_try_handle_inject_command(const char *line)
{
    char mode[16] = {0};
    unsigned seq = 0;

    if (strncmp(line, "OTAINJECT,", 10) != 0) {
        return false;
    }

    if (strcmp(line, "OTAINJECT,clear") == 0) {
        s_inject_mode = OTA_INJECT_NONE;
        ble_message_send("{\"motor\":\"DC\",\"otainject\":\"clear\"}\n");
        return true;
    }

    if (sscanf(line, "OTAINJECT,%15[^,],%u", mode, &seq) != 2 || seq > 255u) {
        ble_message_send("{\"motor\":\"DC\",\"otainject\":\"error\",\"msg\":\"usage: OTAINJECT,drop_data|drop_ack,<seq>\"}\n");
        return true;
    }

    if (strcmp(mode, "drop_data") == 0) {
        s_inject_mode = OTA_INJECT_DROP_DATA;
    } else if (strcmp(mode, "drop_ack") == 0) {
        s_inject_mode = OTA_INJECT_DROP_ACK;
    } else {
        ble_message_send("{\"motor\":\"DC\",\"otainject\":\"error\",\"msg\":\"unknown mode\"}\n");
        return true;
    }
    s_inject_seq = (uint8_t)seq;
    ble_message_send_fmt("{\"motor\":\"DC\",\"otainject\":\"armed\",\"mode\":\"%s\",\"seq\":%u}\n",
                         mode, seq);
    return true;
}

bool ota_try_handle_command(const char *line)
{
    unsigned node = 0, size = 0;
    unsigned long crc = 0;
    uint8_t expected_mask = 0;
    uint8_t ack_leader = 0;
    uint8_t go_remaining = 0;
    uint8_t final_expected = 0;
    uint8_t final_done = 0;

    if (strncmp(line, "OTA,", 4) != 0) {
        return false;
    }
    if (sscanf(line, "OTA,%u,%u,%lx", &node, &size, &crc) != 3 ||
        !ota_node_is_app_target(node) || size == 0) {
        ble_message_send("{\"motor\":\"DC\",\"ota\":\"error\",\"msg\":\"usage: OTA,<node>,<size>,<crc32hex> (node 1-6 or 255 broadcast)\"}\n");
        return true;
    }
    if (node == OTA_NODE_BROADCAST) {
        expected_mask = enum_manager_present_mask();
    }

    /* Claim the UART + CAN bus for the whole transaction: from here until we
     * return, the diag task and main loop must stay silent (see ota_is_active).
     * Pre-transfer notifications go to BLE only — a single 'C' byte ('D'C'... in
     * "DC") on the host UART would trip the host's XMODEM CRC-mode detector and
     * desync the handshake. The final result is sent over both links once the
     * binary phase is over and the host is back in line-reading mode. */
    s_ota_active = true;
    s_ota_broadcast_mode = false;
    s_ota_expected_mask = 0;
    s_ota_done_mask = 0;
    s_ota_ack_leader = 0;
    ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"start\",\"id\":%u,\"size\":%u}\n", node, size);

    if (node == OTA_NODE_BROADCAST) {
        if (expected_mask == 0u) {
            ble_only("{\"motor\":\"DC\",\"ota\":\"boot_scan\",\"reason\":\"empty_enum\"}\n");
            if (!scan_bootloader_mask(OTA_BROADCAST_BOOT_WAIT_MS, &expected_mask, &ack_leader)) {
                s_ota_broadcast_mode = false;
                s_ota_expected_mask = 0;
                s_ota_done_mask = 0;
                s_ota_ack_leader = 0;
                s_ota_active = false;
                ble_message_send("{\"motor\":\"DC\",\"ota\":\"error\",\"msg\":\"broadcast OTA needs enumerated app nodes or bootloader nodes\"}\n");
                return true;
            }
        } else {
            reboot_target_robust((uint8_t)node);
            if (!wait_for_bootloader_mask(expected_mask, OTA_BROADCAST_BOOT_WAIT_MS, &ack_leader)) {
                s_ota_broadcast_mode = false;
                s_ota_expected_mask = 0;
                s_ota_done_mask = 0;
                s_ota_ack_leader = 0;
                s_ota_active = false;
                ble_message_send("{\"motor\":\"DC\",\"ota\":\"error\",\"msg\":\"broadcast bootloader readiness check failed\"}\n");
                return true;
            }
        }
        s_ota_broadcast_mode = true;
        s_ota_expected_mask = expected_mask;
        s_ota_done_mask = 0;
        s_ota_ack_leader = ack_leader;
        ble_only_fmt("{\"motor\":\"DC\",\"ota\":\"ack_leader\",\"id\":%u,\"mask\":%u}\n",
                     (unsigned)ack_leader, (unsigned)expected_mask);
    } else {
        reboot_target_robust((uint8_t)node);
        if (!wait_for_bootloader((uint8_t)node, 5000)) {
            s_ota_broadcast_mode = false;
            s_ota_expected_mask = 0;
            s_ota_done_mask = 0;
            s_ota_ack_leader = 0;
            s_ota_active = false;
            ble_message_send("{\"motor\":\"DC\",\"ota\":\"error\",\"msg\":\"target did not enter bootloader\"}\n");
            return true;
        }
    }
    if (!ota_start((uint8_t)node, size)) {
        s_ota_broadcast_mode = false;
        s_ota_expected_mask = 0;
        s_ota_done_mask = 0;
        s_ota_ack_leader = 0;
        s_ota_active = false;
        ble_message_send("{\"motor\":\"DC\",\"ota\":\"error\",\"msg\":\"START not acked (erase failed?)\"}\n");
        return true;
    }

    ble_only("{\"motor\":\"DC\",\"ota\":\"xfer\"}\n");

    /* --- binary phase: keep the host UART clean for XMODEM --- */
    uint8_t seq = 0;
    bool ok = xmodem_receive_and_forward(size, &seq);

    if (!ok) {
        s_ota_broadcast_mode = false;
        s_ota_expected_mask = 0;
        s_ota_done_mask = 0;
        s_ota_ack_leader = 0;
        s_ota_active = false;
        ble_message_send("{\"motor\":\"DC\",\"ota\":\"error\",\"msg\":\"xmodem/transfer failed\"}\n");
        return true;
    }
    if (!ota_end_strict((uint32_t)crc)) {
        s_ota_broadcast_mode = false;
        s_ota_expected_mask = 0;
        s_ota_done_mask = 0;
        s_ota_ack_leader = 0;
        s_ota_active = false;
        ble_message_send("{\"motor\":\"DC\",\"ota\":\"error\",\"msg\":\"image CRC/size rejected by node\"}\n");
        return true;
    }
    if (s_ota_broadcast_mode) {
        if (!ota_go_broadcast(s_ota_expected_mask, &go_remaining)) {
            uint8_t done_mask = s_ota_done_mask;
            final_expected = s_ota_expected_mask;
            s_ota_broadcast_mode = false;
            s_ota_expected_mask = 0;
            s_ota_done_mask = 0;
            s_ota_ack_leader = 0;
            s_ota_active = false;
            ble_message_send_fmt("{\"motor\":\"DC\",\"ota\":\"error\",\"msg\":\"GO not confirmed by all broadcast nodes\",\"id\":%u,\"expected\":%u,\"done\":%u,\"go_remaining\":%u}\n",
                                 node, (unsigned)final_expected, (unsigned)done_mask,
                                 (unsigned)go_remaining);
            return true;
        }
    } else {
        ota_go();
    }

    final_expected = s_ota_expected_mask;
    final_done = s_ota_done_mask;
    s_ota_broadcast_mode = false;
    s_ota_expected_mask = 0;
    s_ota_done_mask = 0;
    s_ota_ack_leader = 0;
    gateway_post_ota_schedule(node == OTA_NODE_BROADCAST ? final_expected :
                              (uint8_t)(1u << (node - 1u)), "app");
    s_ota_active = false;
    ble_message_send_fmt("{\"motor\":\"DC\",\"ota\":\"done\",\"id\":%u,\"expected\":%u,\"done\":%u,\"go_remaining\":%u}\n",
                         node, (unsigned)final_expected, (unsigned)final_done,
                         (unsigned)go_remaining);
    return true;
}

/*
 * Phase B of a combined firmware update: flash the target's 16 KB BOOTLOADER
 * region over CAN. Identical wire flow to ota_try_handle_command(), except the
 * node is put into app-side bootloader-receive mode (CONFIG 0xB2) instead of
 * being rebooted into its bootloader — the running app is the one writing the
 * boot region, since the bootloader cannot rewrite itself. On GO the node
 * resets into the new bootloader.
 *
 * Host line: "OTABL,<node>,<size>,<crc32hex>" followed by an XMODEM-1K transfer
 * of the BOOTLOADER .bin (linked at 0x08000000, <= 16 KB).
 *
 * DANGER: from START (which erases the boot region) until a verified image is
 * committed, the node has no valid bootloader — a power loss in that window
 * bricks it (SWD recovery only). Run only with stable power.
 */
bool ota_try_handle_bootloader_command(const char *line)
{
    unsigned node = 0, size = 0;
    unsigned long crc = 0;

    if (strncmp(line, "OTABL,", 6) != 0) {
        return false;
    }
    if (sscanf(line, "OTABL,%u,%u,%lx", &node, &size, &crc) != 3 ||
        !ota_node_is_single(node) || size == 0) {
        ble_message_send("{\"motor\":\"DC\",\"otabl\":\"error\",\"msg\":\"usage: OTABL,<node>,<size>,<crc32hex> (node 1-6 only; broadcast disabled)\"}\n");
        return true;
    }

    s_ota_active = true;
    ble_only_fmt("{\"motor\":\"DC\",\"otabl\":\"start\",\"id\":%u,\"size\":%u}\n", node, size);

    enter_app_bootloader_update((uint8_t)node);
    if (!wait_for_bootloader((uint8_t)node, 5000)) {
        s_ota_active = false;
        ble_message_send("{\"motor\":\"DC\",\"otabl\":\"error\",\"msg\":\"target did not enter bootloader-update mode\"}\n");
        return true;
    }
    if (!ota_start((uint8_t)node, size)) {
        s_ota_active = false;
        ble_message_send("{\"motor\":\"DC\",\"otabl\":\"error\",\"msg\":\"START not acked (boot erase failed?)\"}\n");
        return true;
    }

    ble_only("{\"motor\":\"DC\",\"otabl\":\"xfer\"}\n");

    uint8_t seq = 0;
    bool ok = xmodem_receive_and_forward(size, &seq);
    if (!ok) {
        s_ota_active = false;
        ble_message_send("{\"motor\":\"DC\",\"otabl\":\"error\",\"msg\":\"xmodem/transfer failed\"}\n");
        return true;
    }
    if (!ota_end_strict((uint32_t)crc)) {
        s_ota_active = false;
        ble_message_send("{\"motor\":\"DC\",\"otabl\":\"error\",\"msg\":\"boot image CRC/size rejected by node\"}\n");
        return true;
    }
    ota_go();   /* node verifies the new boot vector and resets into it */

    gateway_post_ota_schedule((uint8_t)(1u << (node - 1u)), "bootloader");
    s_ota_active = false;
    ble_message_send_fmt("{\"motor\":\"DC\",\"otabl\":\"done\",\"id\":%u}\n", node);
    return true;
}
