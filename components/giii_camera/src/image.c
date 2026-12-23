#include <string.h>

#include "giii/camera/camera.h"

static void rgb(uint16_t p, uint32_t *r, uint32_t *g, uint32_t *b)
{
    *r = ((p >> 11) & 0x1Fu) * 255u / 31u;
    *g = ((p >> 5) & 0x3Fu) * 255u / 63u;
    *b = (p & 0x1Fu) * 255u / 31u;
}

static uint16_t px16(const uint8_t *row, uint16_t x)
{
    return (uint16_t)(row[(size_t)x * 2] | (row[(size_t)x * 2 + 1] << 8));
}

static bool image_ok(const giii_image_t *i)
{
    uint8_t bpp = giii_pix_bytes(i->fmt);
    return i->data != NULL && i->w > 0 && i->h > 0 && bpp != 0 && i->stride >= i->w * bpp &&
           (i->fmt == GIII_PIX_RGB565 || i->fmt == GIII_PIX_GRAY8);
}

giii_err_t giii_img_crop(const giii_frame_t *src, const giii_img_rect_t *r, giii_image_t *dst)
{
    uint8_t bpp = giii_pix_bytes(src->fmt);
    if (bpp == 0 || r->w == 0 || r->h == 0 || (uint32_t)r->x + r->w > src->w ||
        (uint32_t)r->y + r->h > src->h || dst->data == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    dst->w = r->w;
    dst->h = r->h;
    dst->fmt = src->fmt;
    dst->stride = (uint16_t)(r->w * bpp);
    for (uint16_t y = 0; y < r->h; y++) {
        memcpy(dst->data + (size_t)y * dst->stride,
               src->data + (size_t)(r->y + y) * src->stride + (size_t)r->x * bpp, dst->stride);
    }
    return GIII_OK;
}

giii_err_t giii_img_resize(const giii_image_t *src, giii_image_t *dst)
{
    if (!image_ok(src) || dst->data == NULL || dst->w == 0 || dst->h == 0) {
        return GIII_ERR_INVALID_ARG;
    }
    uint8_t bpp = giii_pix_bytes(src->fmt);
    dst->fmt = src->fmt;
    dst->stride = (uint16_t)(dst->w * bpp);
    for (uint16_t y = 0; y < dst->h; y++) {
        uint32_t sy = (uint32_t)y * src->h / dst->h;
        for (uint16_t x = 0; x < dst->w; x++) {
            uint32_t sx = (uint32_t)x * src->w / dst->w;
            memcpy(dst->data + (size_t)y * dst->stride + (size_t)x * bpp,
                   src->data + (size_t)sy * src->stride + (size_t)sx * bpp, bpp);
        }
    }
    return GIII_OK;
}

giii_err_t giii_img_rotate(const giii_image_t *src, uint8_t quarter, giii_image_t *dst)
{
    if (!image_ok(src) || dst->data == NULL || quarter < 1 || quarter > 3) {
        return GIII_ERR_INVALID_ARG;
    }
    uint8_t bpp = giii_pix_bytes(src->fmt);
    bool swap = quarter != 2;
    dst->w = swap ? src->h : src->w;
    dst->h = swap ? src->w : src->h;
    dst->fmt = src->fmt;
    dst->stride = (uint16_t)(dst->w * bpp);
    for (uint16_t y = 0; y < src->h; y++) {
        for (uint16_t x = 0; x < src->w; x++) {
            uint32_t dx;
            uint32_t dy;
            if (quarter == 1) { /* clockwise */
                dx = (uint32_t)src->h - 1 - y;
                dy = x;
            } else if (quarter == 2) {
                dx = (uint32_t)src->w - 1 - x;
                dy = (uint32_t)src->h - 1 - y;
            } else {
                dx = y;
                dy = (uint32_t)src->w - 1 - x;
            }
            memcpy(dst->data + (size_t)dy * dst->stride + (size_t)dx * bpp,
                   src->data + (size_t)y * src->stride + (size_t)x * bpp, bpp);
        }
    }
    return GIII_OK;
}

giii_err_t giii_img_gray(const giii_image_t *src, giii_image_t *dst)
{
    if (!image_ok(src) || src->fmt != GIII_PIX_RGB565 || dst->data == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    dst->w = src->w;
    dst->h = src->h;
    dst->fmt = GIII_PIX_GRAY8;
    dst->stride = src->w;
    for (uint16_t y = 0; y < src->h; y++) {
        const uint8_t *row = src->data + (size_t)y * src->stride;
        for (uint16_t x = 0; x < src->w; x++) {
            uint32_t r, g, b;
            rgb(px16(row, x), &r, &g, &b);
            dst->data[(size_t)y * dst->stride + x] = (uint8_t)((77 * r + 150 * g + 29 * b) >> 8);
        }
    }
    return GIII_OK;
}

giii_err_t giii_img_color_stats(const giii_image_t *src, const giii_img_rect_t *rect,
                                giii_color_stats_t *out)
{
    if (!image_ok(src)) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_img_rect_t full = {0, 0, src->w, src->h};
    const giii_img_rect_t *r = rect != NULL ? rect : &full;
    if (r->w == 0 || r->h == 0 || (uint32_t)r->x + r->w > src->w ||
        (uint32_t)r->y + r->h > src->h) {
        return GIII_ERR_INVALID_ARG;
    }
    uint64_t sr = 0, sg = 0, sb = 0;
    for (uint16_t y = r->y; y < r->y + r->h; y++) {
        const uint8_t *row = src->data + (size_t)y * src->stride;
        for (uint16_t x = r->x; x < r->x + r->w; x++) {
            uint32_t pr, pg, pb;
            if (src->fmt == GIII_PIX_RGB565) {
                rgb(px16(row, x), &pr, &pg, &pb);
            } else {
                pr = pg = pb = row[x];
            }
            sr += pr;
            sg += pg;
            sb += pb;
        }
    }
    uint64_t n = (uint64_t)r->w * r->h;
    out->r = (uint8_t)(sr / n);
    out->g = (uint8_t)(sg / n);
    out->b = (uint8_t)(sb / n);
    int mx =
        out->r > out->g ? (out->r > out->b ? out->r : out->b) : (out->g > out->b ? out->g : out->b);
    int mn =
        out->r < out->g ? (out->r < out->b ? out->r : out->b) : (out->g < out->b ? out->g : out->b);
    out->brightness = (uint8_t)mx;
    int d = mx - mn;
    if (d <= 0 || d * 100 < mx * 15) {
        out->hue_bucket = 255; /* no meaningful colour: grey, black or white */
        return GIII_OK;
    }
    int h; /* degrees */
    if (mx == out->r) {
        h = 60 * (out->g - out->b) / d;
    } else if (mx == out->g) {
        h = 120 + 60 * (out->b - out->r) / d;
    } else {
        h = 240 + 60 * (out->r - out->g) / d;
    }
    h = (h + 360 + 15) % 360; /* buckets centred on 0, 30, 60, ... */
    out->hue_bucket = (uint8_t)(h / 30);
    return GIII_OK;
}

size_t giii_img_bmp_size(uint16_t w, uint16_t h)
{
    size_t row = ((size_t)w * 3 + 3) & ~(size_t)3;
    return 54 + row * h;
}

static void le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

size_t giii_img_bmp(const giii_image_t *src, uint8_t *out, size_t cap)
{
    if (!image_ok(src)) {
        return 0;
    }
    size_t total = giii_img_bmp_size(src->w, src->h);
    if (cap < total) {
        return 0;
    }
    size_t row = ((size_t)src->w * 3 + 3) & ~(size_t)3;
    memset(out, 0, 54);
    out[0] = 'B';
    out[1] = 'M';
    le32(out + 2, (uint32_t)total);
    le32(out + 10, 54);
    le32(out + 14, 40);
    le32(out + 18, src->w);
    le32(out + 22, src->h); /* positive: bottom-up rows */
    out[26] = 1;
    out[28] = 24;
    le32(out + 34, (uint32_t)(row * src->h));
    for (uint16_t y = 0; y < src->h; y++) {
        const uint8_t *s = src->data + (size_t)(src->h - 1 - y) * src->stride;
        uint8_t *d = out + 54 + row * y;
        memset(d + (size_t)src->w * 3, 0, row - (size_t)src->w * 3);
        for (uint16_t x = 0; x < src->w; x++) {
            uint32_t r, g, b;
            if (src->fmt == GIII_PIX_RGB565) {
                rgb(px16(s, x), &r, &g, &b);
            } else {
                r = g = b = s[x];
            }
            d[(size_t)x * 3] = (uint8_t)b;
            d[(size_t)x * 3 + 1] = (uint8_t)g;
            d[(size_t)x * 3 + 2] = (uint8_t)r;
        }
    }
    return total;
}

/* --- providers ------------------------------------------------------------------------- */

static giii_err_t gray_provider(void *ctx, const giii_image_t *in, giii_image_t *out)
{
    (void)ctx;
    return giii_img_gray(in, out);
}

static const giii_img_provider_t k_gray = {
    .name = "gray", .native = true, .process = gray_provider};

void giii_img_registry_init(giii_img_registry_t *r)
{
    memset(r, 0, sizeof(*r));
    r->p[r->n++] = &k_gray;
}

giii_err_t giii_img_register(giii_img_registry_t *r, const giii_img_provider_t *p)
{
    if (p == NULL || p->name == NULL || p->process == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    if (giii_img_find(r, p->name) != NULL) {
        return GIII_ERR_EXISTS;
    }
    if (r->n >= GIII_IMG_MAX_PROVIDERS) {
        return GIII_ERR_NO_SPACE;
    }
    r->p[r->n++] = p;
    return GIII_OK;
}

const giii_img_provider_t *giii_img_find(const giii_img_registry_t *r, const char *name)
{
    for (uint8_t i = 0; i < r->n; i++) {
        if (strcmp(r->p[i]->name, name) == 0) {
            return r->p[i];
        }
    }
    return NULL;
}
