#include <string.h>

#include "giii/net/blemidi.h"

/* 03B80E5A-EDE8-4B33-A751-6CE34EC4C700 / 7772E5DB-3868-4112-A1A9-F2669D106BF3, little endian */
const uint8_t giii_blemidi_service_uuid[16] = {0x00, 0xC7, 0xC4, 0x4E, 0xE3, 0x6C, 0x51, 0xA7,
                                               0x33, 0x4B, 0xE8, 0xED, 0x5A, 0x0E, 0xB8, 0x03};
const uint8_t giii_blemidi_char_uuid[16] = {0xF3, 0x6B, 0x10, 0x9D, 0x66, 0xF2, 0xA9, 0xA1,
                                            0x12, 0x41, 0x68, 0x38, 0xDB, 0xE5, 0x72, 0x77};

/* Data bytes after a status byte; -1 = SysEx / variable, -2 = not a status byte to send. */
static int data_len(uint8_t status)
{
    if (status < 0x80) {
        return -2;
    }
    if (status < 0xF0) {
        uint8_t hi = status & 0xF0;
        return (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
    }
    switch (status) {
    case 0xF0:
        return -1;
    case 0xF1:
    case 0xF3:
        return 1;
    case 0xF2:
        return 2;
    case 0xF6:
    case 0xF8:
    case 0xFA:
    case 0xFB:
    case 0xFC:
    case 0xFE:
    case 0xFF:
        return 0;
    default:
        return -2; /* F4 F5 F7 F9 FD: undefined or not a message start */
    }
}

void giii_blemidi_enc_init(giii_blemidi_enc_t *e, uint16_t mtu)
{
    memset(e, 0, sizeof(*e));
    uint16_t cap = mtu > 3 ? (uint16_t)(mtu - 3) : 20;
    e->cap = cap > GIII_BLEMIDI_MAX_PACKET ? GIII_BLEMIDI_MAX_PACKET : cap;
}

giii_err_t giii_blemidi_add(giii_blemidi_enc_t *e, uint16_t ts_ms, const uint8_t *msg, size_t len)
{
    if (msg == NULL || len == 0) {
        return GIII_ERR_INVALID_ARG;
    }
    int n = data_len(msg[0]);
    if (n == -2) {
        return GIII_ERR_INVALID_ARG;
    }
    if (n == -1) {
        if (len < 2 || msg[len - 1] != 0xF7) {
            return GIII_ERR_INVALID_ARG;
        }
        for (size_t i = 1; i + 1 < len; i++) {
            if (msg[i] & 0x80) {
                return GIII_ERR_INVALID_ARG;
            }
        }
    } else {
        if (len != (size_t)n + 1) {
            return GIII_ERR_INVALID_ARG;
        }
        for (size_t i = 1; i < len; i++) {
            if (msg[i] & 0x80) {
                return GIII_ERR_INVALID_ARG;
            }
        }
    }
    uint8_t high = (uint8_t)((ts_ms >> 7) & 0x3F);
    uint8_t low = (uint8_t)(ts_ms & 0x7F);
    /* SysEx: F0 data... then a timestamp byte before the closing F7 */
    size_t need = 1 + len + (n == -1 ? 1 : 0);
    if (e->len == 0) {
        need += 1; /* header */
    } else if (high != e->ts_high) {
        return GIII_ERR_OVERFLOW; /* the header holds one timestamp high part per packet */
    }
    if (e->len + need > e->cap) {
        return e->len == 0 ? GIII_ERR_UNSUPPORTED /* never fits */ : GIII_ERR_OVERFLOW;
    }
    if (e->len == 0) {
        e->ts_high = high;
        e->buf[e->len++] = (uint8_t)(0x80 | high);
    }
    e->buf[e->len++] = (uint8_t)(0x80 | low);
    if (n == -1) {
        memcpy(&e->buf[e->len], msg, len - 1);
        e->len = (uint16_t)(e->len + len - 1);
        e->buf[e->len++] = (uint8_t)(0x80 | low);
        e->buf[e->len++] = 0xF7;
    } else {
        memcpy(&e->buf[e->len], msg, len);
        e->len = (uint16_t)(e->len + len);
    }
    return GIII_OK;
}

uint16_t giii_blemidi_take(giii_blemidi_enc_t *e, uint8_t *out, uint16_t cap)
{
    uint16_t n = e->len <= cap ? e->len : 0;
    memcpy(out, e->buf, n);
    e->len = 0;
    return n;
}

void giii_blemidi_dec_init(giii_blemidi_dec_t *d)
{
    memset(d, 0, sizeof(*d));
}

static void sysex_byte(giii_blemidi_dec_t *d, uint8_t b)
{
    if (d->sysex_len < GIII_BLEMIDI_SYSEX_MAX) {
        d->sysex[d->sysex_len++] = b;
    } else {
        d->sysex_overflow = true; /* too long for us: dropped when it ends */
    }
}

static giii_err_t bad(giii_blemidi_dec_t *d)
{
    d->malformed++;
    d->in_sysex = false;
    d->running = 0;
    return GIII_ERR_CORRUPT;
}

giii_err_t giii_blemidi_decode(giii_blemidi_dec_t *d, const uint8_t *p, size_t len,
                               giii_blemidi_cb cb, void *ctx)
{
    if (len < 2 || (p[0] & 0xC0) != 0x80) {
        return bad(d);
    }
    uint16_t high = p[0] & 0x3F;
    int last_low = -1;
    uint16_t ts = 0;
    size_t i = 1;
    /* a SysEx from the previous packet continues with plain data bytes */
    if (d->in_sysex) {
        while (i < len && !(p[i] & 0x80)) {
            sysex_byte(d, p[i++]);
        }
    }
    while (i < len) {
        uint8_t b = p[i];
        if (b & 0x80) {
            /* timestamp byte */
            int low = b & 0x7F;
            if (last_low >= 0 && low < last_low) {
                high = (uint16_t)((high + 1) & 0x3F); /* low part wrapped inside the packet */
            }
            last_low = low;
            ts = (uint16_t)((high << 7) | (uint16_t)low);
            if (++i >= len) {
                return bad(d); /* timestamp with nothing after it */
            }
            b = p[i];
            if (!(b & 0x80)) {
                if (d->in_sysex) {
                    return bad(d);
                }
                /* running status after a timestamp: handled below as data */
            } else {
                i++;
                if (d->in_sysex) {
                    if (b == 0xF7) {
                        sysex_byte(d, 0xF7);
                        if (!d->sysex_overflow && cb != NULL) {
                            cb(ctx, d->sysex_ts, d->sysex, d->sysex_len);
                        }
                        d->in_sysex = false;
                        continue;
                    }
                    if (b >= 0xF8) {
                        if (cb != NULL) {
                            cb(ctx, ts, &b, 1); /* real-time inside SysEx */
                        }
                        continue;
                    }
                    return bad(d);
                }
                int n = data_len(b);
                if (n == -2) {
                    return bad(d);
                }
                if (n == -1) {
                    d->in_sysex = true;
                    d->sysex_len = 0;
                    d->sysex_overflow = false;
                    d->sysex_ts = ts;
                    sysex_byte(d, 0xF0);
                    while (i < len && !(p[i] & 0x80)) {
                        sysex_byte(d, p[i++]);
                    }
                    continue;
                }
                if (b >= 0xF8) {
                    if (cb != NULL) {
                        cb(ctx, ts, &b, 1); /* real-time does not touch running status */
                    }
                    continue;
                }
                if (i + (size_t)n > len) {
                    return bad(d);
                }
                uint8_t msg[3] = {b, 0, 0};
                for (int k = 0; k < n; k++) {
                    if (p[i] & 0x80) {
                        return bad(d);
                    }
                    msg[1 + k] = p[i++];
                }
                d->running = b < 0xF0 ? b : 0; /* system common cancels running status */
                if (cb != NULL) {
                    cb(ctx, ts, msg, (size_t)n + 1);
                }
                continue;
            }
        }
        /* data byte: running status (with or without its own timestamp byte) */
        if (d->running == 0 || last_low < 0) {
            return bad(d);
        }
        int n = data_len(d->running);
        if (i + (size_t)n > len) {
            return bad(d);
        }
        uint8_t msg[3] = {d->running, 0, 0};
        for (int k = 0; k < n; k++) {
            if (p[i] & 0x80) {
                return bad(d);
            }
            msg[1 + k] = p[i++];
        }
        if (cb != NULL) {
            cb(ctx, ts, msg, (size_t)n + 1);
        }
    }
    return GIII_OK;
}
