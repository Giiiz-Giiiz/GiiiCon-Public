#include "giii/gfx/canvas.h"

#include <stdlib.h>
#include <string.h>

giii_err_t giii_canvas_init(giii_canvas_t *c, uint16_t *px, int16_t w, int16_t h, int16_t stride)
{
    if (c == NULL || px == NULL || w <= 0 || h <= 0 || stride < w) {
        return GIII_ERR_INVALID_ARG;
    }
    c->px = px;
    c->w = w;
    c->h = h;
    c->stride = stride;
    giii_canvas_reset_clip(c);
    return GIII_OK;
}

bool giii_rect_intersect(giii_rect_t a, giii_rect_t b, giii_rect_t *out)
{
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = (a.x + a.w) < (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int y1 = (a.y + a.h) < (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    if (x1 <= x0 || y1 <= y0) {
        *out = (giii_rect_t){0, 0, 0, 0};
        return false;
    }
    *out = (giii_rect_t){(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0)};
    return true;
}

giii_rect_t giii_rect_union(giii_rect_t a, giii_rect_t b)
{
    if (giii_rect_empty(a)) {
        return b;
    }
    if (giii_rect_empty(b)) {
        return a;
    }
    int x0 = a.x < b.x ? a.x : b.x;
    int y0 = a.y < b.y ? a.y : b.y;
    int x1 = (a.x + a.w) > (b.x + b.w) ? (a.x + a.w) : (b.x + b.w);
    int y1 = (a.y + a.h) > (b.y + b.h) ? (a.y + a.h) : (b.y + b.h);
    return (giii_rect_t){(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0)};
}

void giii_canvas_reset_clip(giii_canvas_t *c)
{
    c->clip = (giii_rect_t){0, 0, c->w, c->h};
}

void giii_canvas_set_clip(giii_canvas_t *c, giii_rect_t r)
{
    giii_rect_intersect(r, (giii_rect_t){0, 0, c->w, c->h}, &c->clip);
}

giii_err_t giii_canvas_sub(giii_canvas_t *out, const giii_canvas_t *parent, giii_rect_t r)
{
    giii_rect_t in;
    if (!giii_rect_intersect(r, (giii_rect_t){0, 0, parent->w, parent->h}, &in)) {
        return GIII_ERR_INVALID_ARG;
    }
    return giii_canvas_init(out, parent->px + (size_t)in.y * (size_t)parent->stride + (size_t)in.x,
                            in.w, in.h, parent->stride);
}

/*
 * Rectangles are int16; reject anything that would not survive the cast, so a
 * huge coordinate from an app cannot wrap around into a "visible" one.
 */
#define COORD_MAX 16384
static inline bool coords_ok(int x, int y, int w, int h)
{
    return x > -COORD_MAX && x < COORD_MAX && y > -COORD_MAX && y < COORD_MAX && w >= 0 &&
           w < COORD_MAX && h >= 0 && h < COORD_MAX;
}

static inline uint16_t *row(const giii_canvas_t *c, int y)
{
    return c->px + (size_t)y * (size_t)c->stride;
}

void giii_fill_rect(giii_canvas_t *c, giii_rect_t r, giii_color_t color)
{
    giii_rect_t d;
    if (!giii_rect_intersect(r, c->clip, &d)) {
        return;
    }
    for (int y = d.y; y < d.y + d.h; y++) {
        uint16_t *p = row(c, y) + d.x;
        for (int x = 0; x < d.w; x++) {
            p[x] = color;
        }
    }
}

void giii_fill(giii_canvas_t *c, giii_color_t color)
{
    giii_fill_rect(c, (giii_rect_t){0, 0, c->w, c->h}, color);
}

void giii_set_pixel(giii_canvas_t *c, int x, int y, giii_color_t color)
{
    if (x >= c->clip.x && y >= c->clip.y && x < c->clip.x + c->clip.w &&
        y < c->clip.y + c->clip.h) {
        row(c, y)[x] = color;
    }
}

void giii_draw_rect(giii_canvas_t *c, giii_rect_t r, giii_color_t color)
{
    if (giii_rect_empty(r)) {
        return;
    }
    giii_fill_rect(c, (giii_rect_t){r.x, r.y, r.w, 1}, color);
    giii_fill_rect(c, (giii_rect_t){r.x, (int16_t)(r.y + r.h - 1), r.w, 1}, color);
    giii_fill_rect(c, (giii_rect_t){r.x, r.y, 1, r.h}, color);
    giii_fill_rect(c, (giii_rect_t){(int16_t)(r.x + r.w - 1), r.y, 1, r.h}, color);
}

void giii_draw_line(giii_canvas_t *c, int x0, int y0, int x1, int y1, giii_color_t color)
{
    /* Bresenham; long lines are bounded by clipping per pixel (cheap at this size). */
    if (abs(x1 - x0) > 4096 || abs(y1 - y0) > 4096) {
        return; /* absurd coordinates from an app: refuse rather than loop for long */
    }
    if (!coords_ok(x0, y0, 0, 0) || !coords_ok(x1, y1, 0, 0)) {
        return;
    }
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        giii_set_pixel(c, x0, y0, color);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void giii_blit(giii_canvas_t *dst, int dx, int dy, const giii_canvas_t *src, giii_rect_t sr,
               int32_t key)
{
    giii_rect_t s;
    if (!coords_ok(dx, dy, 0, 0) ||
        !giii_rect_intersect(sr, (giii_rect_t){0, 0, src->w, src->h}, &s)) {
        return;
    }
    dx += s.x - sr.x;
    dy += s.y - sr.y;
    giii_rect_t d;
    if (!giii_rect_intersect((giii_rect_t){(int16_t)dx, (int16_t)dy, s.w, s.h}, dst->clip, &d)) {
        return;
    }
    int ox = s.x + (d.x - dx);
    int oy = s.y + (d.y - dy);
    for (int y = 0; y < d.h; y++) {
        const uint16_t *sp = row(src, oy + y) + ox;
        uint16_t *dp = row(dst, d.y + y) + d.x;
        if (key < 0) {
            memmove(dp, sp, (size_t)d.w * sizeof(uint16_t));
        } else {
            for (int x = 0; x < d.w; x++) {
                if (sp[x] != (uint16_t)key) {
                    dp[x] = sp[x];
                }
            }
        }
    }
}

void giii_draw_bitmap1(giii_canvas_t *c, int x, int y, const uint8_t *bits, int w, int h,
                       giii_color_t fg)
{
    int nb = (w + 7) / 8;
    giii_rect_t d;
    if (!coords_ok(x, y, w, h) ||
        !giii_rect_intersect((giii_rect_t){(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h}, c->clip,
                             &d)) {
        return;
    }
    for (int yy = d.y; yy < d.y + d.h; yy++) {
        const uint8_t *r = bits + (size_t)(yy - y) * (size_t)nb;
        uint16_t *p = row(c, yy);
        for (int xx = d.x; xx < d.x + d.w; xx++) {
            int bx = xx - x;
            if (r[bx >> 3] & (0x80 >> (bx & 7))) {
                p[xx] = fg;
            }
        }
    }
}

giii_color_t giii_blend(giii_color_t under, giii_color_t over, uint8_t a)
{
    uint32_t r = ((over >> 11) * a + (under >> 11) * (255u - a)) / 255u;
    uint32_t g = (((over >> 5) & 0x3F) * a + ((under >> 5) & 0x3F) * (255u - a)) / 255u;
    uint32_t b = ((over & 0x1F) * a + (under & 0x1F) * (255u - a)) / 255u;
    return (giii_color_t)((r << 11) | (g << 5) | b);
}

void giii_blend_mask(giii_canvas_t *c, int x, int y, const uint8_t *mask, int w, int h,
                     int mask_stride, giii_color_t color)
{
    giii_rect_t d;
    if (!coords_ok(x, y, w, h) ||
        !giii_rect_intersect((giii_rect_t){(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h}, c->clip,
                             &d)) {
        return;
    }
    for (int yy = d.y; yy < d.y + d.h; yy++) {
        const uint8_t *m = mask + (size_t)(yy - y) * (size_t)mask_stride;
        uint16_t *p = row(c, yy);
        for (int xx = d.x; xx < d.x + d.w; xx++) {
            uint8_t a = m[xx - x];
            if (a == 255) {
                p[xx] = color;
            } else if (a != 0) {
                p[xx] = giii_blend(p[xx], color, a);
            }
        }
    }
}
