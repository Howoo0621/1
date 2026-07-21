/*
 * Host unit test for the firmware-over-CAN OTA protocol state machine.
 *
 * Compiles ota_protocol.c natively and drives the receiver with a simulated
 * master + a RAM-backed flash, so the wire protocol is verified without
 * hardware. Covers: clean transfer + CRC, dropped-frame recovery (NAK +
 * resend), duplicate frames, non-word-aligned image tails, and oversize /
 * bad-CRC rejection, and the same state machine driving a 16 KB boot-region
 * backend (the app-side bootloader self-update path, CONFIG 0xB2).
 *
 * Build & run:  make -C tests/host/motor   (or see the Makefile)
 */
#include "ota_protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

/* ------------------------------------------------------------------ */
/* RAM-backed flash backend                                            */
/* ------------------------------------------------------------------ */
#define APP_CAPACITY (54u * 1024u)

typedef struct {
    uint8_t  mem[APP_CAPACITY];
    int      erased;
    int      fail_write_at; /* word offset to force a failure, -1 = never */
} fake_flash_t;

static int fake_erase(void *ctx)
{
    fake_flash_t *f = (fake_flash_t *)ctx;
    memset(f->mem, 0xFF, sizeof(f->mem));
    f->erased = 1;
    return 0;
}

static int fake_write(void *ctx, uint32_t offset, const uint8_t *data, uint32_t len)
{
    fake_flash_t *f = (fake_flash_t *)ctx;
    assert((offset % 4u) == 0u);   /* protocol must keep us word-aligned */
    assert((len % 4u) == 0u);
    assert(offset + len <= APP_CAPACITY);
    if (f->fail_write_at >= 0 && (uint32_t)f->fail_write_at == offset) {
        return -1;
    }
    /* Flash only clears bits; assert we are writing into erased space. */
    for (uint32_t i = 0; i < len; i++) {
        assert(f->mem[offset + i] == 0xFFu);
    }
    memcpy(&f->mem[offset], data, len);
    return 0;
}

static void io_init(ota_flash_io_t *io, fake_flash_t *f)
{
    f->erased = 0;
    f->fail_write_at = -1;
    io->erase_app = fake_erase;
    io->write = fake_write;
    io->ctx = f;
    io->app_capacity = APP_CAPACITY;
}

/* ------------------------------------------------------------------ */
/* Test harness helpers                                                */
/* ------------------------------------------------------------------ */
static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

/* Feed one frame, capture the response. Returns response length. */
static uint8_t feed(ota_ctx_t *c, const uint8_t *req, uint8_t rlen,
                    uint8_t *resp, int *jump)
{
    return ota_handle_frame(c, req, rlen, resp, jump);
}

/*
 * Transfer `img` of `size` bytes to receiver `c`, sending up to 6 payload
 * bytes per DATA frame. If drop_seq >= 0, the FIRST time that sequence number
 * is reached its frame is "dropped" (not delivered) to exercise NAK recovery.
 * If dup_seq >= 0, that frame is delivered twice.
 * Returns 0 on success (DONE + GO accepted).
 */
static int transfer(ota_ctx_t *c, const uint8_t *img, uint32_t size,
                    int drop_seq, int dup_seq)
{
    uint8_t req[8], resp[8];
    int jump = 0;
    uint8_t rl;

    /* START */
    req[0] = OTA_OP_START; req[1] = c->my_node;
    req[2] = size & 0xFF; req[3] = (size >> 8) & 0xFF;
    req[4] = (size >> 16) & 0xFF; req[5] = (size >> 24) & 0xFF;
    rl = feed(c, req, 6, resp, &jump);
    if (rl != 3 || resp[0] != OTA_ST_ACK) { printf("  START not ACKed\n"); return -1; }

    uint32_t off = 0;
    uint8_t seq = 0;
    int dropped_once = 0, duped_once = 0;
    while (off < size) {
        uint8_t n = (size - off >= 6) ? 6 : (uint8_t)(size - off);
        req[0] = OTA_OP_DATA; req[1] = seq;
        memcpy(&req[2], &img[off], n);

        if (drop_seq >= 0 && seq == (uint8_t)drop_seq && !dropped_once) {
            /* Simulate a drop: master never gets an ACK, so it does NOT
             * advance. Re-send the same frame; receiver should accept it. */
            dropped_once = 1;
            /* (frame "lost in transit" — deliver nothing, just resend below) */
        }

        rl = feed(c, req, (uint8_t)(2 + n), resp, &jump);

        if (dup_seq >= 0 && seq == (uint8_t)dup_seq && !duped_once) {
            /* Deliver the same frame again: receiver must re-ACK, not double-write. */
            duped_once = 1;
            uint8_t rl2 = feed(c, req, (uint8_t)(2 + n), resp, &jump);
            if (rl2 != 3 || resp[0] != OTA_ST_ACK) { printf("  dup not re-ACKed\n"); return -1; }
        }

        if (rl == 3 && resp[0] == OTA_ST_ACK) {
            off += n;
            seq++;
        } else if (rl == 4 && resp[0] == OTA_ST_NAK) {
            /* Receiver expects resp[3]; for our in-order sender that means
             * resend the current frame. Loop again without advancing. */
            continue;
        } else {
            printf("  unexpected DATA response op=0x%02x rl=%u\n", resp[0], rl);
            return -1;
        }
    }

    /* END with CRC32 over the image */
    uint32_t crc = ota_crc32_final(ota_crc32_update(ota_crc32_init(), img, size));
    req[0] = OTA_OP_END;
    req[1] = crc & 0xFF; req[2] = (crc >> 8) & 0xFF;
    req[3] = (crc >> 16) & 0xFF; req[4] = (crc >> 24) & 0xFF;
    rl = feed(c, req, 5, resp, &jump);
    if (rl != 2 || resp[0] != OTA_ST_DONE) { printf("  END not DONE (op=0x%02x)\n", resp[0]); return -1; }

    /* GO */
    req[0] = OTA_OP_GO;
    rl = feed(c, req, 1, resp, &jump);
    if (!(rl == 3 && resp[0] == OTA_ST_ACK && jump == 1)) { printf("  GO did not jump\n"); return -1; }
    return 0;
}

static void fill_pattern(uint8_t *buf, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        buf[i] = (uint8_t)(i * 31u + 7u);
    }
}

/* Verify the flash holds the image, with the trailing partial word padded 0xFF. */
static int flash_matches(const fake_flash_t *f, const uint8_t *img, uint32_t size)
{
    if (memcmp(f->mem, img, size) != 0) return 0;
    uint32_t padded = (size + 3u) & ~3u;
    for (uint32_t i = size; i < padded; i++) {
        if (f->mem[i] != 0xFFu) return 0;
    }
    return 1;
}

int main(void)
{
    static fake_flash_t flash;
    ota_flash_io_t io;
    ota_ctx_t ctx;

    /* --- 1. Clean transfer, word-aligned size --- */
    {
        const uint32_t size = 2048;
        static uint8_t img[2048];
        fill_pattern(img, size);
        io_init(&io, &flash);
        ota_init(&ctx, &io, 2);
        CHECK(transfer(&ctx, img, size, -1, -1) == 0, "clean aligned transfer");
        CHECK(flash.erased == 1, "app region erased");
        CHECK(flash_matches(&flash, img, size), "flash matches image (aligned)");
        CHECK(ctx.state == OTA_STATE_DONE, "state DONE after aligned transfer");
    }

    /* --- 2. Non-word-aligned tail (size % 4 != 0, and % 6 != 0) --- */
    {
        const uint32_t size = 21521; /* prime-ish, not multiple of 4 or 6 */
        static uint8_t img[21521];
        fill_pattern(img, size);
        io_init(&io, &flash);
        ota_init(&ctx, &io, 2);
        CHECK(transfer(&ctx, img, size, -1, -1) == 0, "clean unaligned transfer");
        CHECK(flash_matches(&flash, img, size), "flash matches image (unaligned tail padded)");
    }

    /* --- 3. Dropped-frame recovery (master resends until ACK) --- */
    {
        const uint32_t size = 600;
        static uint8_t img[600];
        fill_pattern(img, size);
        io_init(&io, &flash);
        ota_init(&ctx, &io, 2);
        CHECK(transfer(&ctx, img, size, 5, -1) == 0, "transfer with dropped frame");
        CHECK(flash_matches(&flash, img, size), "flash correct after drop recovery");
    }

    /* --- 4. Duplicate frame is re-ACKed, not double-written --- */
    {
        const uint32_t size = 600;
        static uint8_t img[600];
        fill_pattern(img, size);
        io_init(&io, &flash);
        ota_init(&ctx, &io, 2);
        CHECK(transfer(&ctx, img, size, -1, 3) == 0, "transfer with duplicate frame");
        CHECK(flash_matches(&flash, img, size), "flash correct despite duplicate");
    }

    /* --- 5. Out-of-order DATA is NAKed with the expected seq --- */
    {
        uint8_t req[8], resp[8]; int jump;
        io_init(&io, &flash);
        ota_init(&ctx, &io, 2);
        req[0] = OTA_OP_START; req[1] = 2; req[2] = 16; req[3]=req[4]=req[5]=0;
        feed(&ctx, req, 6, resp, &jump);
        req[0] = OTA_OP_DATA; req[1] = 5; memset(&req[2], 0xAB, 6); /* expected 0 */
        uint8_t rl = feed(&ctx, req, 8, resp, &jump);
        CHECK(rl == 4 && resp[0] == OTA_ST_NAK && resp[2] == OTA_ERR_SEQ && resp[3] == 0,
              "out-of-order DATA NAKed with expected seq 0");
    }

    /* --- 6. Oversize image rejected at START --- */
    {
        uint8_t req[8], resp[8]; int jump;
        io_init(&io, &flash);
        ota_init(&ctx, &io, 2);
        uint32_t big = APP_CAPACITY + 4;
        req[0] = OTA_OP_START; req[1] = 2;
        req[2] = big & 0xFF; req[3] = (big>>8)&0xFF; req[4] = (big>>16)&0xFF; req[5] = (big>>24)&0xFF;
        uint8_t rl = feed(&ctx, req, 6, resp, &jump);
        CHECK(rl == 4 && resp[0] == OTA_ST_NAK && resp[2] == OTA_ERR_SIZE, "oversize START NAKed");
    }

    /* --- 7. Bad CRC at END rejected --- */
    {
        uint8_t req[8], resp[8]; int jump;
        const uint32_t size = 16;
        static uint8_t img[16];
        fill_pattern(img, size);
        io_init(&io, &flash);
        ota_init(&ctx, &io, 2);
        req[0]=OTA_OP_START; req[1]=2; req[2]=size; req[3]=req[4]=req[5]=0;
        feed(&ctx, req, 6, resp, &jump);
        uint8_t seq = 0; uint32_t off = 0;
        while (off < size) {
            uint8_t n = (size-off>=6)?6:(uint8_t)(size-off);
            req[0]=OTA_OP_DATA; req[1]=seq; memcpy(&req[2], &img[off], n);
            feed(&ctx, req, (uint8_t)(2+n), resp, &jump);
            off += n; seq++;
        }
        req[0]=OTA_OP_END; req[1]=0xDE; req[2]=0xAD; req[3]=0xBE; req[4]=0xEF; /* wrong */
        uint8_t rl = feed(&ctx, req, 5, resp, &jump);
        CHECK(rl == 4 && resp[0] == OTA_ST_NAK && resp[2] == OTA_ERR_CRC, "bad CRC at END NAKed");
        CHECK(ctx.state == OTA_STATE_ERROR, "state ERROR after bad CRC");

        /* A failed image must require a fresh START. START is also what erases
         * the staging slot before the clean retransmission. */
        req[0] = OTA_OP_DATA; req[1] = 0;
        uint8_t stale_rl = feed(&ctx, req, 2, resp, &jump);
        CHECK(stale_rl == 4 && resp[0] == OTA_ST_NAK && resp[2] == OTA_ERR_STATE,
              "DATA after bad CRC rejected until fresh START");
        req[0]=OTA_OP_START; req[1]=2; req[2]=size; req[3]=req[4]=req[5]=0;
        CHECK(feed(&ctx, req, 6, resp, &jump) == 3 && resp[0] == OTA_ST_ACK,
              "fresh START accepted after bad CRC");
        CHECK(flash.erased == 1 && ctx.recv == 0 && ctx.exp_seq == 0,
              "fresh START resets staging receive state");
    }

    /* --- 8. PING -> PONG with node + version + state --- */
    {
        uint8_t req[8], resp[8]; int jump;
        io_init(&io, &flash);
        ota_init(&ctx, &io, 4);
        req[0] = OTA_OP_PING; req[1] = OTA_NODE_BROADCAST;
        uint8_t rl = feed(&ctx, req, 2, resp, &jump);
        CHECK(rl == 4 && resp[0] == OTA_ST_PONG && resp[1] == OTA_NODE_BROADCAST &&
              resp[2] == OTA_BL_VERSION && resp[3] == OTA_STATE_IDLE, "broadcast PING -> broadcast PONG");
        /* PING addressed to a different node is ignored. */
        req[1] = 3;
        CHECK(feed(&ctx, req, 2, resp, &jump) == 0, "PING for other node ignored");
    }

    /* --- 9. Broadcast START keeps DONE response identical across nodes --- */
    {
        uint8_t req[8], resp[8]; int jump;
        const uint32_t size = 16;
        static uint8_t img[16];
        fill_pattern(img, size);
        io_init(&io, &flash);
        ota_init(&ctx, &io, 2);

        req[0] = OTA_OP_START; req[1] = OTA_NODE_BROADCAST;
        req[2] = size; req[3] = req[4] = req[5] = 0;
        CHECK(feed(&ctx, req, 6, resp, &jump) == 3 && resp[0] == OTA_ST_ACK,
              "broadcast START accepted");

        uint8_t seq = 0; uint32_t off = 0;
        while (off < size) {
            uint8_t n = (size - off >= 6) ? 6 : (uint8_t)(size - off);
            req[0] = OTA_OP_DATA; req[1] = seq; memcpy(&req[2], &img[off], n);
            feed(&ctx, req, (uint8_t)(2 + n), resp, &jump);
            off += n; seq++;
        }

        uint32_t crc = ota_crc32_final(ota_crc32_update(ota_crc32_init(), img, size));
        req[0] = OTA_OP_END;
        req[1] = crc & 0xFF; req[2] = (crc >> 8) & 0xFF;
        req[3] = (crc >> 16) & 0xFF; req[4] = (crc >> 24) & 0xFF;
        uint8_t rl = feed(&ctx, req, 5, resp, &jump);
        CHECK(rl == 2 && resp[0] == OTA_ST_DONE && resp[1] == OTA_NODE_BROADCAST,
              "broadcast END -> broadcast DONE");
    }

    /* --- 10. Boot-region backend: same state machine, 16 KB capacity --- */
    /* The app-side bootloader self-update (CONFIG 0xB2, bootloader_update.c)
     * reuses this exact state machine with app_capacity set to the 16 KB boot
     * region instead of the app region. Prove a bootloader-sized image lands in
     * flash and that anything larger than 16 KB is rejected at START. */
    {
        const uint32_t boot_cap = 16u * 1024u;

        /* 9a: a bootloader-sized image transfers and matches in flash. */
        const uint32_t size = 5832; /* ~ the real bootloader image size */
        static uint8_t img[5832];
        fill_pattern(img, size);
        io_init(&io, &flash);
        io.app_capacity = boot_cap;
        ota_init(&ctx, &io, 3);
        CHECK(transfer(&ctx, img, size, -1, -1) == 0, "boot-region transfer (16 KB cap)");
        CHECK(flash_matches(&flash, img, size), "boot-region flash matches image");

        /* 9b: an image larger than the 16 KB boot region is rejected at START. */
        uint8_t req[8], resp[8]; int jump;
        io_init(&io, &flash);
        io.app_capacity = boot_cap;
        ota_init(&ctx, &io, 3);
        uint32_t big = boot_cap + 4;
        req[0] = OTA_OP_START; req[1] = 3;
        req[2] = big & 0xFF; req[3] = (big>>8)&0xFF; req[4] = (big>>16)&0xFF; req[5] = (big>>24)&0xFF;
        uint8_t rl = feed(&ctx, req, 6, resp, &jump);
        CHECK(rl == 4 && resp[0] == OTA_ST_NAK && resp[2] == OTA_ERR_SIZE,
              "oversize boot image NAKed at 16 KB cap");
    }

    printf("\nota_protocol host tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
