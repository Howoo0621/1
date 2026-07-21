/*
 * Host integration test for the firmware-over-CAN OTA *master bridge*.
 *
 * The slave receive state machine (motor_control_apm32/common/ota_protocol.c)
 * has its own host test. This test exercises the other, previously untested,
 * half of the wire protocol: the ESP32 master bridge in main/app/ota.c —
 * XMODEM-1K reception, 6-byte CAN DATA chunking, rolling sequence numbers, and
 * size clamping — by compiling the *real* ota.c natively against fake HALs.
 *
 * Both production implementations run unmodified and meet over a single-process
 * loopback:
 *
 *     XMODEM sender SM  --UART-->  ota.c (real)  --CAN-->  ota_protocol.c (real)
 *      (this file)                  (master)                  (slave)  --> RAM flash
 *
 * The sender SM mirrors tools/ota_flash.py; the CAN fake feeds REQ frames into
 * the slave state machine and returns its responses. A clean run must land the
 * exact image bytes in the slave's RAM flash and have the slave commit (GO).
 *
 * This catches cross-implementation desync — chunking off-by-ones, seq rollover
 * across XMODEM packet boundaries, and the XMODEM-pad-vs-image-size clamp — that
 * no single-sided test can see.
 *
 * Build & run:  make -C tests/host/ble
 */
#include "minunit.h"

#include "ota.h"             /* ota_try_handle_command, ota_is_active (real) */
#include "ota_protocol.h"    /* slave state machine + ids/ops/crc (real)     */
#include "ota_layout.h"      /* OTA_APP_CAPACITY                              */

/* HAL prototypes we provide fakes for, so signatures are checked. */
#include "hal_uart.h"
#include "hal_can.h"
#include "hal_system.h"
#include "hal_ble.h"
#include "ble_message.h"
#include "app_config.h"      /* MASTER_CAN_ID                                 */

#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>

/* CONFIG ext-cmds ota.c sends on MASTER_CAN_ID before a transfer:
 *   0xB0 reboots the app into its CAN bootloader (app-image update), and
 *   0xB2 puts the running app into bootloader-receive mode (boot-image update). */
#define REBOOT_CMD  0xB0u
#define UPDATE_CMD  0xB2u

/* XMODEM control bytes (same set ota.c uses). */
#define X_SOH 0x01u
#define X_STX 0x02u
#define X_EOT 0x04u
#define X_ACK 0x06u
#define X_NAK 0x15u
#define X_CAN 0x18u
#define X_CRC 0x43u   /* 'C' */

#define TEST_NODE 2u
#define APP_BROADCAST_NODE OTA_NODE_BROADCAST
#define CAN_CONFIG_BROADCAST_TARGET 0u

/* ------------------------------------------------------------------ */
/* Fake host UART: two ring buffers between the sender SM and ota.c.    */
/* tm = bytes the master will read; fm = control bytes the master wrote. */
/* ------------------------------------------------------------------ */
static uint8_t  tm_buf[4096];
static unsigned tm_r, tm_w;
static uint8_t  fm_buf[512];
static unsigned fm_r, fm_w;

static void tm_push(uint8_t b) { tm_buf[tm_w & 4095] = b; tm_w++; }
static int  tm_pop(void)       { return (tm_r == tm_w) ? -1 : (int)tm_buf[tm_r++ & 4095]; }
static void fm_push(uint8_t b) { fm_buf[fm_w & 511] = b; fm_w++; }
static int  fm_pop(void)       { return (fm_r == fm_w) ? -1 : (int)fm_buf[fm_r++ & 511]; }

/* ------------------------------------------------------------------ */
/* XMODEM-1K sender state machine (mirrors tools/ota_flash.py).         */
/* ------------------------------------------------------------------ */
enum { SND_WAIT_C, SND_WAIT_ACK, SND_WAIT_EOT_ACK, SND_DONE, SND_ABORT };

static const uint8_t *s_img;
static uint32_t       s_size;
static uint32_t       s_pos;        /* next image byte to send            */
static uint32_t       s_last_clen;  /* image bytes in the in-flight block */
static unsigned       s_block;      /* 1-based XMODEM block number         */
static int            s_sstate;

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

/* Enqueue the XMODEM packet for the current block/pos into tm (whole packet
 * atomically, so the master drains it fully before the next pump). */
static void sender_enqueue_block(void)
{
    uint32_t remaining = s_size - s_pos;
    uint32_t clen = (remaining > 1024u) ? 1024u : remaining;
    int data_len = (clen <= 128u) ? 128 : 1024;
    uint8_t blk = (uint8_t)(s_block & 0xFFu);
    uint8_t data[1024];

    for (int i = 0; i < data_len; i++) {
        data[i] = (i < (int)clen) ? s_img[s_pos + i] : 0x1Au; /* XMODEM pad */
    }
    uint16_t crc = crc16_ccitt(data, data_len);

    tm_push((uint8_t)((data_len == 128) ? X_SOH : X_STX));
    tm_push(blk);
    tm_push((uint8_t)(0xFFu - blk));
    for (int i = 0; i < data_len; i++) tm_push(data[i]);
    tm_push((uint8_t)(crc >> 8));
    tm_push((uint8_t)(crc & 0xFFu));

    s_last_clen = clen;
}

/* Drive the sender forward by consuming whatever control bytes the master has
 * written. Called lazily whenever the master reads an empty UART. */
static void sender_pump(void)
{
    for (;;) {
        int c = fm_pop();
        if (c < 0) return;

        switch (s_sstate) {
        case SND_WAIT_C:
            if (c == X_CRC) { sender_enqueue_block(); s_sstate = SND_WAIT_ACK; }
            break;
        case SND_WAIT_ACK:
            if (c == X_ACK) {
                s_pos += s_last_clen;
                s_block++;
                if (s_pos >= s_size) { tm_push(X_EOT); s_sstate = SND_WAIT_EOT_ACK; }
                else                 { sender_enqueue_block(); }
            } else if (c == X_NAK || c == X_CRC) {
                sender_enqueue_block();          /* resend current block */
            } else if (c == X_CAN) {
                s_sstate = SND_ABORT;
            }
            break;
        case SND_WAIT_EOT_ACK:
            if (c == X_ACK)      s_sstate = SND_DONE;
            else if (c == X_NAK) tm_push(X_EOT);
            else if (c == X_CAN) s_sstate = SND_ABORT;
            break;
        default:
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Fake CAN: route REQ frames into the slave, queue its responses.     */
/* ------------------------------------------------------------------ */
#define SLAVE_CAP ((uint32_t)OTA_APP_CAPACITY)
static uint8_t  slave_mem[SLAVE_CAP];
static ota_ctx_t   g_slave;
static ota_flash_io_t g_slave_io;

static int slave_erase(void *ctx)
{
    (void)ctx;
    memset(slave_mem, 0xFF, sizeof(slave_mem));
    return 0;
}
static int slave_write(void *ctx, uint32_t off, const uint8_t *data, uint32_t len)
{
    (void)ctx;
    assert((off % 4u) == 0u);            /* protocol must stay word-aligned */
    assert((len % 4u) == 0u);
    assert(off + len <= SLAVE_CAP);
    for (uint32_t i = 0; i < len; i++) {
        assert(slave_mem[off + i] == 0xFFu);   /* writing into erased space */
    }
    memcpy(&slave_mem[off], data, len);
    return 0;
}

typedef struct { uint8_t d[8]; uint8_t n; } can_frame_t;
static can_frame_t cq[32];
static unsigned    cq_r, cq_w;

static uint32_t g_tick;
static bool     g_reboot_seen;       /* 0xB0 CONFIG frame observed */
static bool     g_bl_update_seen;    /* 0xB2 CONFIG frame observed */
static bool     g_slave_jumped;
static unsigned g_data_frames;
static unsigned g_go_frames;
static uint8_t  g_last_config_target;
static uint8_t  g_last_ping_node;
static uint8_t  g_last_start_node;
static bool     g_duplicate_responses;
static uint8_t  g_present_mask;
static uint8_t  g_post_sync_mask;
static const char *g_post_sync_region;
static char     g_last_msg[160];

static void queue_can_response(const uint8_t *resp, uint8_t n)
{
    can_frame_t f;
    memcpy(f.d, resp, n);
    f.n = n;
    cq[cq_w & 31] = f;
    cq_w++;
}

bool hal_can_send(uint32_t id, const uint8_t *data, uint8_t len, uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (id == OTA_CAN_ID_REQ) {
        if (len >= 2 && data[0] == OTA_OP_PING) g_last_ping_node = data[1];
        if (len >= 2 && data[0] == OTA_OP_START) g_last_start_node = data[1];
        if (len > 0 && data[0] == OTA_OP_DATA) g_data_frames++;
        if (len > 0 && data[0] == OTA_OP_GO) g_go_frames++;
        if (g_slave_jumped) {
            return true;
        }
        uint8_t resp[8];
        int jump = 0;
        uint8_t n = ota_handle_frame(&g_slave, data, len, resp, &jump);
        if (jump) g_slave_jumped = true;
        if (n > 0) {
            queue_can_response(resp, n);
            if (g_duplicate_responses &&
                (resp[0] == OTA_ST_ACK || resp[0] == OTA_ST_DONE)) {
                queue_can_response(resp, n);
            }
        }
    } else if (id == MASTER_CAN_ID) {
        if (len >= 5 && data[0] == 0x02) {
            g_last_config_target = data[1];
            if (data[4] == REBOOT_CMD) g_reboot_seen = true;
            if (data[4] == UPDATE_CMD) g_bl_update_seen = true;
        }
    }
    return true;
}

bool hal_can_receive(uint32_t *id, uint8_t *data, uint8_t *len, uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (cq_r == cq_w) return false;
    can_frame_t f = cq[cq_r & 31];
    cq_r++;
    *id = OTA_CAN_ID_RESP;
    memcpy(data, f.d, f.n);
    *len = f.n;
    return true;
}

/* ------------------------------------------------------------------ */
/* Fake UART / system clock / BLE / messaging                          */
/* ------------------------------------------------------------------ */
int hal_uart_read(uint8_t *buf, int max_len, uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (tm_r == tm_w) sender_pump();     /* starved: let the sender react */
    int i = 0;
    while (i < max_len) {
        int c = tm_pop();
        if (c < 0) break;
        buf[i++] = (uint8_t)c;
    }
    return i;
}

int hal_uart_write(const uint8_t *data, int len)
{
    for (int i = 0; i < len; i++) fm_push(data[i]);
    return len;
}

/* Monotonic on every call so the master's deadline loops always progress
 * (a path with no CAN response eventually times out instead of spinning). */
uint32_t hal_system_get_tick_ms(void) { return g_tick++; }
void     hal_delay_ms(uint32_t ms)    { g_tick += ms; }

bool hal_ble_send(const uint8_t *data, uint16_t len) { (void)data; (void)len; return true; }

uint8_t enum_manager_present_mask(void)
{
    return g_present_mask;
}

void gateway_post_ota_schedule(uint8_t expected_mask, const char *region)
{
    g_post_sync_mask = expected_mask;
    g_post_sync_region = region;
}

void ble_message_send(const char *msg)
{
    snprintf(g_last_msg, sizeof(g_last_msg), "%s", msg);
}
void ble_message_send_fmt(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_msg, sizeof(g_last_msg), fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* Test harness                                                        */
/* ------------------------------------------------------------------ */
static uint8_t g_img[32768];

static void fill_pattern(uint8_t *buf, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) buf[i] = (uint8_t)(i * 31u + 7u);
}

static uint32_t crc32_image(const uint8_t *d, uint32_t n)
{
    return ota_crc32_final(ota_crc32_update(ota_crc32_init(), d, n));
}

/* DATA frames the master actually emits: it forwards each XMODEM packet
 * (<=1024 image bytes) independently as 6-byte CAN frames, so every packet
 * boundary forces a short final frame. The count is therefore the sum of
 * ceil(take/6) per packet, not ceil(size/6) over the whole image. */
static unsigned expected_data_frames(uint32_t size)
{
    unsigned frames = 0;
    uint32_t pos = 0;
    while (pos < size) {
        uint32_t take = (size - pos > 1024u) ? 1024u : (size - pos);
        frames += (take + 5u) / 6u;     /* ceil(take / 6) */
        pos += take;
    }
    return frames;
}

static bool flash_matches(uint32_t size)
{
    if (memcmp(slave_mem, g_img, size) != 0) return false;
    uint32_t padded = (size + 3u) & ~3u;     /* trailing partial word -> 0xFF */
    for (uint32_t i = size; i < padded; i++) {
        if (slave_mem[i] != 0xFFu) return false;
    }
    return true;
}

static void reset_world(uint32_t size)
{
    tm_r = tm_w = fm_r = fm_w = 0;
    cq_r = cq_w = 0;
    g_tick = 0;
    g_reboot_seen = false;
    g_bl_update_seen = false;
    g_slave_jumped = false;
    g_data_frames = 0;
    g_go_frames = 0;
    g_last_config_target = 0xEEu;
    g_last_ping_node = 0xEEu;
    g_last_start_node = 0xEEu;
    g_duplicate_responses = false;
    g_present_mask = 0u;
    g_post_sync_mask = 0u;
    g_post_sync_region = NULL;
    g_last_msg[0] = '\0';

    s_img = g_img;
    s_size = size;
    s_pos = 0;
    s_last_clen = 0;
    s_block = 1;
    s_sstate = SND_WAIT_C;

    g_slave_io.erase_app   = slave_erase;
    g_slave_io.write       = slave_write;
    g_slave_io.ctx         = NULL;
    g_slave_io.app_capacity = SLAVE_CAP;
    ota_init(&g_slave, &g_slave_io, (uint8_t)TEST_NODE);   /* IDLE: bootloader */
}

/* Run one full transfer of `size` bytes through the real master + slave.
 * is_bl selects the OTABL (boot-image) flow instead of OTA (app-image); the
 * master framing is identical, only the entry command and pre-roll differ. */
static void run_transfer_node_injected(uint32_t size, bool is_bl, unsigned command_node,
                                       bool duplicate_responses,
                                       const char *inject_line,
                                       int expected_data_frame_extra,
                                       bool broadcast_already_in_bootloader)
{
    char label[64];
    snprintf(label, sizeof(label), "%s node=%u size=%u",
             is_bl ? "OTABL" : "OTA", command_node, (unsigned)size);

    fill_pattern(g_img, size);
    reset_world(size);
    g_duplicate_responses = duplicate_responses;
    if (command_node == APP_BROADCAST_NODE) {
        g_present_mask = broadcast_already_in_bootloader
                         ? 0u
                         : (uint8_t)(1u << (TEST_NODE - 1u));
    }
    if (inject_line != NULL) {
        bool armed = ota_try_handle_inject_command(inject_line);
        CHECK(armed && strstr(g_last_msg, "armed") != NULL, "OTA injection command armed");
    }

    uint32_t crc = crc32_image(g_img, size);
    char line[80];
    snprintf(line, sizeof(line), is_bl ? "OTABL,%u,%u,%08lx" : "OTA,%u,%u,%08lx",
             command_node, (unsigned)size, (unsigned long)crc);

    bool ok = is_bl ? ota_try_handle_bootloader_command(line)
                    : ota_try_handle_command(line);
    sender_pump();   /* let the sender consume the master's final EOT ACK */

    char msg[96];
    snprintf(msg, sizeof(msg), "%s: command handled", label);
    CHECK(ok, msg);
    if (is_bl) {
        snprintf(msg, sizeof(msg), "%s: 0xB2 enter-bootloader-update frame sent", label);
        CHECK(g_bl_update_seen && !g_reboot_seen, msg);
    } else if (broadcast_already_in_bootloader) {
        snprintf(msg, sizeof(msg), "%s: no app reboot needed when bootloader is already online", label);
        CHECK(!g_reboot_seen && !g_bl_update_seen, msg);
    } else {
        snprintf(msg, sizeof(msg), "%s: 0xB0 reboot-to-bootloader frame sent", label);
        CHECK(g_reboot_seen && !g_bl_update_seen, msg);
    }
    if (!broadcast_already_in_bootloader) {
        uint8_t expected_config_target =
            (command_node == APP_BROADCAST_NODE) ? CAN_CONFIG_BROADCAST_TARGET : (uint8_t)command_node;
        snprintf(msg, sizeof(msg), "%s: CONFIG target byte is correct", label);
        CHECK(g_last_config_target == expected_config_target, msg);
    }
    uint8_t expected_ping_node =
        (command_node == APP_BROADCAST_NODE) ? (uint8_t)TEST_NODE : (uint8_t)command_node;
    snprintf(msg, sizeof(msg), "%s: PING node byte is correct", label);
    CHECK(g_last_ping_node == expected_ping_node, msg);
    snprintf(msg, sizeof(msg), "%s: START node byte is correct", label);
    CHECK(g_last_start_node == (uint8_t)command_node, msg);
    snprintf(msg, sizeof(msg), "%s: slave received exactly size bytes", label);
    CHECK(g_slave.recv == size, msg);
    snprintf(msg, sizeof(msg), "%s: slave committed (END->DONE)", label);
    CHECK(g_slave.state == OTA_STATE_DONE, msg);
    snprintf(msg, sizeof(msg), "%s: slave jumped to app (GO)", label);
    CHECK(g_slave_jumped, msg);
    snprintf(msg, sizeof(msg), "%s: broadcast app OTA uses repeated GO", label);
    CHECK(command_node != APP_BROADCAST_NODE || g_go_frames >= 2, msg);
    snprintf(msg, sizeof(msg), "%s: slave flash matches image", label);
    CHECK(flash_matches(size), msg);
    snprintf(msg, sizeof(msg), "%s: sender saw clean EOT ack", label);
    CHECK(s_sstate == SND_DONE, msg);
    snprintf(msg, sizeof(msg), "%s: exact 6-byte per-packet DATA chunking", label);
    CHECK(g_data_frames == expected_data_frames(size) + expected_data_frame_extra, msg);
    snprintf(msg, sizeof(msg), "%s: 'done' reported and OTA released", label);
    CHECK(strstr(g_last_msg, "done") != NULL && !ota_is_active(), msg);
    uint8_t expected_post_sync_mask = (command_node == APP_BROADCAST_NODE)
                                      ? (uint8_t)(1u << (TEST_NODE - 1u))
                                      : (uint8_t)(1u << (command_node - 1u));
    snprintf(msg, sizeof(msg), "%s: post-sync expected mask is correct", label);
    CHECK(g_post_sync_mask == expected_post_sync_mask, msg);
    snprintf(msg, sizeof(msg), "%s: post-sync region is correct", label);
    CHECK(g_post_sync_region != NULL &&
          strcmp(g_post_sync_region, is_bl ? "bootloader" : "app") == 0, msg);
    snprintf(msg, sizeof(msg), "%s: done message includes OTA masks", label);
    CHECK(command_node != APP_BROADCAST_NODE ||
          (strstr(g_last_msg, "expected") != NULL &&
           strstr(g_last_msg, "go_remaining") != NULL), msg);
}

static void run_transfer_node(uint32_t size, bool is_bl, unsigned command_node,
                              bool duplicate_responses)
{
    run_transfer_node_injected(size, is_bl, command_node, duplicate_responses,
                               NULL, 0, false);
}

static void run_transfer_cmd(uint32_t size, bool is_bl)
{
    run_transfer_node(size, is_bl, TEST_NODE, false);
}

/* End-to-end across sizes that stress every framing seam:
 *   1      : single SOH packet, 3-byte trailing-word pad
 *   6      : exactly one CAN DATA frame
 *   100    : SOH packet, XMODEM pads 100->128 but only 100 bytes reach the slave
 *   128    : SOH boundary, no pad
 *   1024   : exactly one STX packet, no pad
 *   1030   : STX(1024) followed by a trailing SOH(128) block
 *   2500   : multi-STX, seq rolls past 256 within the transfer
 *   8000   : many STX packets, several seq wraps
 *   21521  : large prime-ish size, unaligned tail + many seq wraps
 */
static void test_sizes(void)
{
    const uint32_t sizes[] = { 1, 6, 100, 128, 1024, 1030, 2500, 8000, 21521 };
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        run_transfer_cmd(sizes[i], false);
    }
}

/* The OTABL (bootloader-image) flow shares the master framing; verify it drives
 * the same clean transfer and emits 0xB2 (not 0xB0). A SOH, an exact-STX, and a
 * multi-packet seq-wrapping size cover the framing seams. */
static void test_bootloader_sizes(void)
{
    const uint32_t sizes[] = { 100, 1024, 2500 };
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        run_transfer_cmd(sizes[i], true);
    }
}

static void test_app_broadcast_node_255(void)
{
    run_transfer_node(2500, false, APP_BROADCAST_NODE, true);
}

static void test_app_broadcast_recovers_empty_enum_from_bootloader(void)
{
    run_transfer_node_injected(2500, false, APP_BROADCAST_NODE, true,
                               NULL, 0, true);
}

static void test_ota_injection_recovers(void)
{
    run_transfer_node_injected(2500, false, TEST_NODE, false,
                               "OTAINJECT,drop_data,5", 0, false);
    run_transfer_node_injected(2500, false, TEST_NODE, false,
                               "OTAINJECT,drop_ack,5", 1, false);
}

/* A non-OTA line is declined so the gateway can parse it as something else, and
 * the two OTA commands do not cross-trigger each other's handler. */
static void test_command_routing(void)
{
    reset_world(0);
    CHECK(ota_try_handle_command("CFG,1,2,3") == false, "non-OTA line returns false");
    CHECK(ota_try_handle_bootloader_command("CFG,1,2,3") == false, "non-OTABL line returns false");
    /* "OTABL," must not be mistaken for an "OTA," command, and vice versa. */
    CHECK(ota_try_handle_command("OTABL,2,4,0") == false, "OTA handler declines OTABL line");
    CHECK(ota_try_handle_bootloader_command("OTA,2,4,0") == false, "OTABL handler declines OTA line");
    CHECK(!g_reboot_seen && !g_bl_update_seen, "declined lines trigger nothing on the bus");
}

/* A malformed OTA header is consumed (returns true) but starts no transfer. */
static void test_bad_node_rejected(void)
{
    reset_world(0);
    bool handled = ota_try_handle_command("OTA,9,100,00000000");  /* node out of 1..6 */
    CHECK(handled, "malformed OTA command is consumed");
    CHECK(!g_reboot_seen, "bad node does not reboot any target");
    CHECK(strstr(g_last_msg, "usage") != NULL, "bad node reports a usage error");
    CHECK(!ota_is_active(), "OTA flag cleared after rejected command");

    reset_world(0);
    handled = ota_try_handle_bootloader_command("OTABL,255,100,00000000");
    CHECK(handled, "bootloader broadcast command is consumed");
    CHECK(!g_bl_update_seen, "bootloader broadcast does not send 0xB2");
    CHECK(strstr(g_last_msg, "broadcast disabled") != NULL,
          "bootloader broadcast reports why it is rejected");
    CHECK(!ota_is_active(), "OTA flag cleared after rejected bootloader broadcast");
}

int main(void)
{
    printf("test_ota_bridge\n");
    RUN(test_sizes);
    RUN(test_bootloader_sizes);
    RUN(test_app_broadcast_node_255);
    RUN(test_app_broadcast_recovers_empty_enum_from_bootloader);
    RUN(test_ota_injection_recovers);
    RUN(test_command_routing);
    RUN(test_bad_node_rejected);
    return SUMMARY();
}
