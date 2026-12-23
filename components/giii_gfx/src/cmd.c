#include "giii/gfx/cmd.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    const uint8_t *p;
    size_t left;
    bool bad;
} rd_t;

static const uint8_t *take(rd_t *r, size_t n)
{
    if (r->bad || n > r->left) {
        r->bad = true;
        return NULL;
    }
    const uint8_t *p = r->p;
    r->p += n;
    r->left -= n;
    return p;
}

static int16_t i16(rd_t *r)
{
    const uint8_t *b = take(r, 2);
    if (b == NULL) {
        return 0;
    }
    uint16_t u = (uint16_t)((unsigned)b[0] | ((unsigned)b[1] << 8));
    int16_t v;
    memcpy(&v, &u, sizeof(v)); /* two's complement reinterpretation, no narrowing */
    return v;
}

/* x, y, w, h in stream order (an initializer list would leave the order of the reads open) */
static giii_rect_t rect(rd_t *r)
{
    giii_rect_t rc;
    rc.x = i16(r);
    rc.y = i16(r);
    rc.w = i16(r);
    rc.h = i16(r);
    return rc;
}

static uint16_t u16(rd_t *r)
{
    return (uint16_t)i16(r);
}

static uint8_t u8(rd_t *r)
{
    const uint8_t *b = take(r, 1);
    return b ? b[0] : 0;
}

static int32_t i32(rd_t *r)
{
    const uint8_t *b = take(r, 4);
    if (b == NULL) {
        return 0;
    }
    uint32_t u =
        (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    int32_t v;
    memcpy(&v, &u, sizeof(v));
    return v;
}

static void add_damage(giii_cmd_result_t *res, const giii_canvas_t *c, giii_rect_t r)
{
    giii_rect_t in;
    if (giii_rect_intersect(r, c->clip, &in)) {
        res->damage = giii_rect_union(res->damage, in);
    }
}

giii_err_t giii_cmd_exec(giii_canvas_t *dst, const giii_cmd_ctx_t *ctx, const uint8_t *buf,
                         size_t len, giii_cmd_result_t *res)
{
    memset(res, 0, sizeof(*res));
    rd_t r = {.p = buf, .left = len};
    giii_rect_t saved_clip = dst->clip;
    giii_err_t err = GIII_OK;
    while (r.left > 0 && err == GIII_OK) {
        if (res->executed >= GIII_CMD_MAX_PER_BATCH) {
            err = GIII_ERR_OVERFLOW;
            break;
        }
        uint8_t op = u8(&r);
        switch (op) {
        case 0x01: {
            giii_color_t col = u16(&r);
            if (!r.bad) {
                giii_fill_rect(dst, dst->clip, col);
                add_damage(res, dst, dst->clip);
            }
            break;
        }
        case 0x02:
        case 0x03: {
            giii_rect_t rc = rect(&r);
            giii_color_t col = u16(&r);
            if (r.bad) {
                break;
            }
            if (op == 0x02) {
                giii_fill_rect(dst, rc, col);
            } else {
                giii_draw_rect(dst, rc, col);
            }
            add_damage(res, dst, rc);
            break;
        }
        case 0x04: {
            int x0 = i16(&r), y0 = i16(&r), x1 = i16(&r), y1 = i16(&r);
            giii_color_t col = u16(&r);
            if (r.bad) {
                break;
            }
            giii_draw_line(dst, x0, y0, x1, y1, col);
            int lx = x0 < x1 ? x0 : x1, ly = y0 < y1 ? y0 : y1;
            add_damage(res, dst,
                       (giii_rect_t){(int16_t)lx, (int16_t)ly, (int16_t)(abs(x1 - x0) + 1),
                                     (int16_t)(abs(y1 - y0) + 1)});
            break;
        }
        case 0x05: {
            giii_rect_t box = rect(&r);
            giii_color_t col = u16(&r);
            uint8_t flags = u8(&r);
            uint16_t n = u16(&r);
            const uint8_t *text = take(&r, n);
            if (r.bad) {
                break;
            }
            giii_text_style_t st = {
                .font = ctx ? ctx->font : NULL, .color = col, .wrap = (flags & 1) != 0};
            giii_draw_text(dst, box, &st, (const char *)text, n);
            add_damage(res, dst, box);
            break;
        }
        case 0x06: {
            uint8_t idx = u8(&r);
            int dx = i16(&r), dy = i16(&r);
            giii_rect_t src = rect(&r);
            int32_t key = i32(&r);
            if (r.bad) {
                break;
            }
            if (ctx == NULL || idx >= ctx->sprite_count) {
                err = GIII_ERR_STALE_HANDLE; /* not one of the app's sprites */
                break;
            }
            if (key < -1 || key > 0xFFFF) {
                err = GIII_ERR_INVALID_ARG;
                break;
            }
            giii_blit(dst, dx, dy, &ctx->sprites[idx], src, key);
            add_damage(res, dst, (giii_rect_t){(int16_t)dx, (int16_t)dy, src.w, src.h});
            break;
        }
        case 0x07: {
            giii_rect_t rc = rect(&r);
            if (r.bad) {
                break;
            }
            if (rc.w < 0) {
                giii_canvas_reset_clip(dst);
            } else {
                giii_canvas_set_clip(dst, rc);
            }
            break;
        }
        default:
            err = GIII_ERR_INVALID_ARG;
            break;
        }
        if (r.bad && err == GIII_OK) {
            err = GIII_ERR_CORRUPT; /* truncated command */
        }
        if (err == GIII_OK) {
            res->executed++;
        }
    }
    dst->clip = saved_clip;
    res->bytes = (uint32_t)(len - r.left);
    return err;
}
