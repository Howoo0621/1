/*
 * ota_protocol.c - firmware-over-CAN bootloader receive state machine.
 * See ota_protocol.h for the wire format and flash layout.
 */
#include "ota_protocol.h"

uint32_t ota_crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    uint32_t i;
    uint8_t bit;

    for (i = 0U; i < len; i++)
    {
        crc ^= data[i];
        for (bit = 0U; bit < 8U; bit++)
        {
            if ((crc & 1UL) != 0UL)
            {
                crc = (crc >> 1) ^ 0xEDB88320UL;
            }
            else
            {
                crc >>= 1;
            }
        }
    }
    return crc;
}

void ota_init(ota_ctx_t *c, const ota_flash_io_t *io, uint8_t my_node)
{
    c->io       = *io;
    c->my_node  = my_node;
    c->active_node = my_node;
    c->ack_leader = my_node;
    c->state    = OTA_STATE_IDLE;
    c->img_size = 0U;
    c->recv     = 0U;
    c->exp_seq  = 0U;
    c->crc      = ota_crc32_init();
    c->wlen     = 0U;
    c->woff     = 0U;
}

static int flush_word(ota_ctx_t *c)
{
    int rc = c->io.write(c->io.ctx, c->woff, c->wbuf, 4U);
    if (rc == 0)
    {
        c->woff += 4U;
        c->wlen = 0U;
    }
    return rc;
}

static int append_bytes(ota_ctx_t *c, const uint8_t *data, uint8_t len)
{
    uint8_t i;

    c->crc = ota_crc32_update(c->crc, data, len);

    for (i = 0U; i < len; i++)
    {
        c->wbuf[c->wlen++] = data[i];
        if (c->wlen == 4U)
        {
            if (flush_word(c) != 0)
            {
                return -1;
            }
        }
    }
    c->recv += len;
    return 0;
}

static uint8_t should_ack_success(const ota_ctx_t *c)
{
    return ((c->active_node != OTA_NODE_BROADCAST) ||
            (c->my_node == c->ack_leader)) ? 1U : 0U;
}

static uint8_t make_ack(uint8_t *resp, uint8_t op, uint8_t next_seq)
{
    resp[0] = OTA_ST_ACK;
    resp[1] = op;
    resp[2] = next_seq;
    return 3U;
}

static uint8_t make_nak(ota_ctx_t *c, uint8_t *resp, uint8_t op,
                        uint8_t err, uint8_t exp_seq)
{
    resp[0] = OTA_ST_NAK;
    resp[1] = op;
    resp[2] = err;
    resp[3] = exp_seq;
    resp[4] = c->my_node;
    return 5U;
}

static uint8_t handle_start(ota_ctx_t *c, const uint8_t *req, uint8_t req_len,
                            uint8_t *resp)
{
    uint8_t node = req[1];
    uint8_t ack_leader = node;
    uint32_t size;

    if ((node != c->my_node) && (node != OTA_NODE_BROADCAST))
    {
        return 0U;
    }

    size = (uint32_t)req[2] | ((uint32_t)req[3] << 8) |
           ((uint32_t)req[4] << 16) | ((uint32_t)req[5] << 24);

    if ((size == 0U) || (size > c->io.app_capacity))
    {
        c->state = OTA_STATE_ERROR;
        return make_nak(c, resp, OTA_OP_START, OTA_ERR_SIZE, 0U);
    }

    if (c->io.erase_app(c->io.ctx) != 0)
    {
        c->state = OTA_STATE_ERROR;
        return make_nak(c, resp, OTA_OP_START, OTA_ERR_FLASH, 0U);
    }

    if (node == OTA_NODE_BROADCAST)
    {
        ack_leader = (req_len >= 7U) ? req[6] : c->my_node;
        if ((ack_leader == 0U) || (ack_leader == OTA_NODE_BROADCAST))
        {
            ack_leader = c->my_node;
        }
    }

    c->img_size = size;
    c->recv     = 0U;
    c->exp_seq  = 0U;
    c->crc      = ota_crc32_init();
    c->wlen     = 0U;
    c->woff     = 0U;
    c->active_node = node;
    c->ack_leader = ack_leader;
    c->state    = OTA_STATE_RECV;

    return should_ack_success(c) ? make_ack(resp, OTA_OP_START, c->exp_seq) : 0U;
}

static uint8_t handle_data(ota_ctx_t *c, const uint8_t *req, uint8_t req_len,
                           uint8_t *resp)
{
    uint8_t seq;
    uint8_t payload_len;
    uint32_t remaining;

    if (c->state != OTA_STATE_RECV)
    {
        return make_nak(c, resp, OTA_OP_DATA, OTA_ERR_STATE, c->exp_seq);
    }

    seq = req[1];
    payload_len = (req_len > 2U) ? (uint8_t)(req_len - 2U) : 0U;
    if (payload_len > 6U)
    {
        payload_len = 6U;
    }

    if (seq == (uint8_t)(c->exp_seq - 1U))
    {
        return should_ack_success(c) ? make_ack(resp, OTA_OP_DATA, c->exp_seq) : 0U;
    }
    if (seq != c->exp_seq)
    {
        return make_nak(c, resp, OTA_OP_DATA, OTA_ERR_SEQ, c->exp_seq);
    }

    remaining = c->img_size - c->recv;
    if ((uint32_t)payload_len > remaining)
    {
        payload_len = (uint8_t)remaining;
    }

    if (append_bytes(c, &req[2], payload_len) != 0)
    {
        c->state = OTA_STATE_ERROR;
        return make_nak(c, resp, OTA_OP_DATA, OTA_ERR_FLASH, c->exp_seq);
    }

    c->exp_seq++;
    return should_ack_success(c) ? make_ack(resp, OTA_OP_DATA, c->exp_seq) : 0U;
}

static uint8_t handle_end(ota_ctx_t *c, const uint8_t *req, uint8_t *resp)
{
    uint32_t want_crc;
    uint32_t got_crc;

    if (c->state == OTA_STATE_DONE)
    {
        resp[0] = OTA_ST_DONE;
        resp[1] = c->my_node;
        return 2U;
    }

    if (c->state != OTA_STATE_RECV)
    {
        return make_nak(c, resp, OTA_OP_END, OTA_ERR_STATE, c->exp_seq);
    }

    if (c->recv != c->img_size)
    {
        return make_nak(c, resp, OTA_OP_END, OTA_ERR_SIZE, c->exp_seq);
    }

    if (c->wlen != 0U)
    {
        while (c->wlen < 4U)
        {
            c->wbuf[c->wlen++] = 0xFFU;
        }
        if (flush_word(c) != 0)
        {
            c->state = OTA_STATE_ERROR;
            return make_nak(c, resp, OTA_OP_END, OTA_ERR_FLASH, c->exp_seq);
        }
    }

    want_crc = (uint32_t)req[1] | ((uint32_t)req[2] << 8) |
               ((uint32_t)req[3] << 16) | ((uint32_t)req[4] << 24);
    got_crc = ota_crc32_final(c->crc);

    if (got_crc != want_crc)
    {
        c->state = OTA_STATE_ERROR;
        return make_nak(c, resp, OTA_OP_END, OTA_ERR_CRC, c->exp_seq);
    }

    c->state = OTA_STATE_DONE;
    resp[0] = OTA_ST_DONE;
    resp[1] = c->my_node;
    return 2U;
}

uint8_t ota_handle_frame(ota_ctx_t *c, const uint8_t *req, uint8_t req_len,
                         uint8_t *resp, int *jump)
{
    *jump = 0;

    if (req_len < 1U)
    {
        return 0U;
    }

    switch (req[0])
    {
        case OTA_OP_PING:
            if ((req_len >= 2U) && (req[1] != c->my_node) &&
                (req[1] != OTA_NODE_BROADCAST))
            {
                return 0U;
            }
            resp[0] = OTA_ST_PONG;
            resp[1] = (req[1] == OTA_NODE_BROADCAST) ? OTA_NODE_BROADCAST : c->my_node;
            resp[2] = OTA_BL_VERSION;
            resp[3] = (uint8_t)c->state;
            return 4U;

        case OTA_OP_START:
            if (req_len < 6U)
            {
                return make_nak(c, resp, OTA_OP_START, OTA_ERR_SIZE, 0U);
            }
            return handle_start(c, req, req_len, resp);

        case OTA_OP_DATA:
            if (req_len < 2U)
            {
                return make_nak(c, resp, OTA_OP_DATA, OTA_ERR_SEQ, c->exp_seq);
            }
            return handle_data(c, req, req_len, resp);

        case OTA_OP_END:
            if (req_len < 5U)
            {
                return make_nak(c, resp, OTA_OP_END, OTA_ERR_CRC, c->exp_seq);
            }
            return handle_end(c, req, resp);

        case OTA_OP_GO:
            if (c->state != OTA_STATE_DONE)
            {
                return make_nak(c, resp, OTA_OP_GO, OTA_ERR_STATE, c->exp_seq);
            }
            *jump = 1;
            return should_ack_success(c) ? make_ack(resp, OTA_OP_GO, c->exp_seq) : 0U;

        default:
            return 0U;
    }
}
