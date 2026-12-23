#include <string.h>

#include "giii/usb/proto.h"

uint16_t giii_usbp_crc16(const uint8_t *p, size_t n)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)(p[i] << 8);
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

uint32_t giii_usbp_crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

size_t giii_usbp_encode(uint8_t *out, size_t cap, uint8_t kind, uint16_t id, uint16_t cmd,
                        const void *payload, size_t len)
{
    size_t total = GIII_USBP_HDR + len + GIII_USBP_TRAILER;
    if (len > GIII_USBP_MAX_PAYLOAD || cap < total || (len > 0 && payload == NULL)) {
        return 0;
    }
    out[0] = GIII_USBP_SOF0;
    out[1] = GIII_USBP_SOF1;
    out[2] = GIII_USBP_FRAMING;
    out[3] = kind;
    giii_usbp_put16(out + 4, id);
    giii_usbp_put16(out + 6, cmd);
    giii_usbp_put16(out + 8, (uint16_t)len);
    giii_usbp_put16(out + 10, giii_usbp_crc16(out, 10));
    if (len > 0) {
        memmove(out + GIII_USBP_HDR, payload, len);
    }
    giii_usbp_put32(out + GIII_USBP_HDR + len, giii_usbp_crc32(out + GIII_USBP_HDR, len));
    return total;
}

void giii_usbp_dec_init(giii_usbp_dec_t *d, uint16_t max_payload, giii_usbp_frame_fn on_frame,
                        giii_usbp_noise_fn on_noise, void *ctx)
{
    memset(d, 0, sizeof(*d));
    d->on_frame = on_frame;
    d->on_noise = on_noise;
    d->ctx = ctx;
    giii_usbp_dec_set_max(d, max_payload);
}

void giii_usbp_dec_set_max(giii_usbp_dec_t *d, uint16_t max_payload)
{
    if (max_payload > GIII_USBP_MAX_PAYLOAD || max_payload == 0) {
        max_payload = GIII_USBP_MAX_PAYLOAD;
    }
    d->max_payload = max_payload;
}

static void noise(giii_usbp_dec_t *d, size_t n)
{
    if (n == 0) {
        return;
    }
    d->noise_bytes += (uint32_t)n;
    if (d->on_noise != NULL) {
        d->on_noise(d->ctx, d->buf, n);
    }
    memmove(d->buf, d->buf + n, d->have - n);
    d->have -= n;
}

static bool header_ok(giii_usbp_dec_t *d)
{
    const uint8_t *h = d->buf;
    if (giii_usbp_get16(h + 10) != giii_usbp_crc16(h, 10) || h[2] != GIII_USBP_FRAMING ||
        h[3] < GIII_USBP_REQ || h[3] > GIII_USBP_DATA) {
        d->bad_header++;
        return false;
    }
    if (giii_usbp_get16(h + 8) > d->max_payload) {
        d->too_long++;
        return false;
    }
    return true;
}

/* Consumes everything in buf that can be decided now. */
static void scan(giii_usbp_dec_t *d)
{
    for (;;) {
        size_t i = 0;
        while (i < d->have && !(d->buf[i] == GIII_USBP_SOF0 &&
                                (i + 1 >= d->have || d->buf[i + 1] == GIII_USBP_SOF1))) {
            i++;
        }
        noise(d, i);
        if (d->have < GIII_USBP_HDR) {
            return;
        }
        if (!header_ok(d)) {
            noise(d, 1);
            continue;
        }
        uint16_t len = giii_usbp_get16(d->buf + 8);
        size_t total = GIII_USBP_HDR + (size_t)len + GIII_USBP_TRAILER;
        if (d->have < total) {
            return;
        }
        if (giii_usbp_get32(d->buf + GIII_USBP_HDR + len) !=
            giii_usbp_crc32(d->buf + GIII_USBP_HDR, len)) {
            d->bad_crc++;
            noise(d, 1);
            continue;
        }
        giii_usbp_frame_t f = {.kind = d->buf[3],
                               .id = giii_usbp_get16(d->buf + 4),
                               .cmd = giii_usbp_get16(d->buf + 6),
                               .len = len,
                               .payload = d->buf + GIII_USBP_HDR};
        d->frames++;
        if (d->on_frame != NULL) {
            d->on_frame(d->ctx, &f);
        }
        memmove(d->buf, d->buf + total, d->have - total);
        d->have -= total;
    }
}

void giii_usbp_dec_feed(giii_usbp_dec_t *d, const uint8_t *data, size_t len)
{
    while (len > 0) {
        size_t n = sizeof(d->buf) - d->have;
        if (n > len) {
            n = len;
        }
        memcpy(d->buf + d->have, data, n);
        d->have += n;
        data += n;
        len -= n;
        scan(d);
    }
}

void giii_usbp_dec_reset(giii_usbp_dec_t *d)
{
    noise(d, d->have);
}
