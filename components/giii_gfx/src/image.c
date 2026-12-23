#include "giii/gfx/image.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    int32_t w, h;
    bool top_down;
    uint16_t bpp;
    uint32_t off, stride;
    uint32_t mask[3]; /* r, g, b for 16 / 32 bits */
} bmp_t;

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static giii_err_t parse(const uint8_t *d, size_t len, bmp_t *b, char *why, size_t why_len)
{
    if (len < 54 || d[0] != 'B' || d[1] != 'M') {
        (void)snprintf(why, why_len, "not a BMP image");
        return GIII_ERR_CORRUPT;
    }
    uint32_t hsize = rd32(d + 14);
    if (hsize < 40 || 14u + hsize > len) {
        (void)snprintf(why, why_len, "BMP header of %u bytes is not supported", (unsigned)hsize);
        return GIII_ERR_UNSUPPORTED;
    }
    int32_t w = (int32_t)rd32(d + 18), h = (int32_t)rd32(d + 22);
    uint16_t planes = rd16(d + 26);
    b->bpp = rd16(d + 28);
    uint32_t comp = rd32(d + 30);
    b->top_down = h < 0;
    b->w = w;
    b->h = h < 0 ? (h < -GIII_BMP_MAX_SIDE ? GIII_BMP_MAX_SIDE + 1 : -h) : h; /* no -INT32_MIN */
    if (planes != 1 || w <= 0 || b->h <= 0 || w > GIII_BMP_MAX_SIDE || b->h > GIII_BMP_MAX_SIDE) {
        (void)snprintf(why, why_len, "BMP of %dx%d is outside 1..%d", (int)w, (int)h,
                       GIII_BMP_MAX_SIDE);
        return GIII_ERR_UNSUPPORTED;
    }
    if (b->bpp == 24 && comp == 0) {
        b->mask[0] = b->mask[1] = b->mask[2] = 0;
    } else if (b->bpp == 16 && comp == 0) {
        b->mask[0] = 0x7C00;
        b->mask[1] = 0x03E0;
        b->mask[2] = 0x001F;
    } else if (b->bpp == 32 && comp == 0) {
        b->mask[0] = 0x00FF0000;
        b->mask[1] = 0x0000FF00;
        b->mask[2] = 0x000000FF;
    } else if ((b->bpp == 16 || b->bpp == 32) && comp == 3) { /* BI_BITFIELDS */
        if (14u + 40u + 12u > len) {
            (void)snprintf(why, why_len, "BMP bit fields are missing");
            return GIII_ERR_CORRUPT;
        }
        for (int i = 0; i < 3; i++) {
            b->mask[i] = rd32(d + 54 + 4 * (size_t)i);
            if (b->mask[i] == 0) {
                (void)snprintf(why, why_len, "BMP bit field %d is empty", i);
                return GIII_ERR_CORRUPT;
            }
        }
    } else {
        (void)snprintf(why, why_len,
                       "BMP with %u bits and compression %u is not supported "
                       "(use uncompressed 16, 24 or 32-bit)",
                       (unsigned)b->bpp, (unsigned)comp);
        return GIII_ERR_UNSUPPORTED;
    }
    b->off = rd32(d + 10);
    b->stride = (((uint32_t)w * b->bpp + 31u) / 32u) * 4u;
    if (b->off < 14u + 40u || b->off > len ||
        (uint64_t)b->stride * (uint64_t)b->h > (uint64_t)(len - b->off)) {
        (void)snprintf(why, why_len, "BMP pixel data is outside the file");
        return GIII_ERR_CORRUPT;
    }
    return GIII_OK;
}

giii_err_t giii_bmp_size(const uint8_t *data, size_t len, int16_t *w, int16_t *h, char *why,
                         size_t why_len)
{
    bmp_t b;
    giii_err_t e = parse(data, len, &b, why, why_len);
    if (e == GIII_OK) {
        *w = (int16_t)b.w;
        *h = (int16_t)b.h;
    }
    return e;
}

/* scales a masked channel to `bits` bits */
static uint32_t chan(uint32_t v, uint32_t mask, int bits)
{
    if (mask == 0) {
        return 0;
    }
    int shift = 0;
    while (shift < 31 && ((mask >> shift) & 1u) == 0) {
        shift++;
    }
    uint32_t m = mask >> shift;
    int width = 0;
    while (width < 32 && ((m >> width) & 1u) != 0) {
        width++;
    }
    uint32_t x = (v & mask) >> shift;
    if (width >= bits) {
        return x >> (width - bits);
    }
    /* widen by repeating the top bits, so full scale stays full scale (31 -> 63) */
    uint32_t wide = x << (bits - width);
    return 2 * width >= bits ? wide | (x >> (2 * width - bits)) : wide;
}

giii_err_t giii_bmp_decode(const uint8_t *data, size_t len, uint16_t *px, size_t cap_px, int16_t *w,
                           int16_t *h, char *why, size_t why_len)
{
    bmp_t b;
    giii_err_t e = parse(data, len, &b, why, why_len);
    if (e != GIII_OK) {
        return e;
    }
    if ((size_t)b.w * (size_t)b.h > cap_px) {
        (void)snprintf(why, why_len, "BMP of %dx%d does not fit", (int)b.w, (int)b.h);
        return GIII_ERR_NO_SPACE;
    }
    for (int32_t y = 0; y < b.h; y++) {
        const uint8_t *row =
            data + b.off + (size_t)b.stride * (size_t)(b.top_down ? y : b.h - 1 - y);
        uint16_t *out = px + (size_t)y * (size_t)b.w;
        for (int32_t x = 0; x < b.w; x++) {
            uint32_t r, g, bl;
            if (b.bpp == 24) {
                const uint8_t *p = row + 3 * (size_t)x;
                bl = p[0] >> 3;
                g = p[1] >> 2;
                r = p[2] >> 3;
            } else {
                uint32_t v = b.bpp == 16 ? rd16(row + 2 * (size_t)x) : rd32(row + 4 * (size_t)x);
                r = chan(v, b.mask[0], 5);
                g = chan(v, b.mask[1], 6);
                bl = chan(v, b.mask[2], 5);
            }
            out[x] = (uint16_t)(r << 11 | g << 5 | bl);
        }
    }
    *w = (int16_t)b.w;
    *h = (int16_t)b.h;
    return GIII_OK;
}
