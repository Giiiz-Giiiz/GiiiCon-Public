/*
 * RGB565 canvases and drawing primitives (#12). Every primitive clips to the
 * canvas (and an optional clip rectangle), so out-of-range coordinates from an
 * app can never write outside the buffer. No fixed sprite or colour limits.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint16_t giii_color_t; /* RGB565, native endianness */

static inline giii_color_t giii_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (giii_color_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

typedef struct {
    int16_t x, y, w, h;
} giii_rect_t;

typedef struct {
    uint16_t *px;
    int16_t w, h;
    int16_t stride; /* pixels per row */
    giii_rect_t clip;
} giii_canvas_t;

giii_err_t giii_canvas_init(giii_canvas_t *c, uint16_t *px, int16_t w, int16_t h, int16_t stride);
/* A view onto part of another canvas (shares pixels). */
giii_err_t giii_canvas_sub(giii_canvas_t *out, const giii_canvas_t *parent, giii_rect_t r);
void giii_canvas_set_clip(giii_canvas_t *c, giii_rect_t r);
void giii_canvas_reset_clip(giii_canvas_t *c);

bool giii_rect_intersect(giii_rect_t a, giii_rect_t b, giii_rect_t *out);
giii_rect_t giii_rect_union(giii_rect_t a, giii_rect_t b);
static inline bool giii_rect_empty(giii_rect_t r)
{
    return r.w <= 0 || r.h <= 0;
}

void giii_fill(giii_canvas_t *c, giii_color_t color);
void giii_fill_rect(giii_canvas_t *c, giii_rect_t r, giii_color_t color);
void giii_draw_rect(giii_canvas_t *c, giii_rect_t r, giii_color_t color);
void giii_draw_line(giii_canvas_t *c, int x0, int y0, int x1, int y1, giii_color_t color);
void giii_set_pixel(giii_canvas_t *c, int x, int y, giii_color_t color);

/* Copies src_rect of src to (dx, dy). key >= 0: pixels equal to key are transparent. */
void giii_blit(giii_canvas_t *dst, int dx, int dy, const giii_canvas_t *src, giii_rect_t src_rect,
               int32_t key);
/* 1 bpp bitmap (rows of ceil(w/8) bytes, MSB first): set bits in `fg`, others untouched. */
void giii_draw_bitmap1(giii_canvas_t *c, int x, int y, const uint8_t *bits, int w, int h,
                       giii_color_t fg);
/* Fills with `color` using an 8-bit coverage mask (antialiased glyphs, shadows). */
void giii_blend_mask(giii_canvas_t *c, int x, int y, const uint8_t *mask, int w, int h,
                     int mask_stride, giii_color_t color);
giii_color_t giii_blend(giii_color_t under, giii_color_t over, uint8_t alpha);

#ifdef __cplusplus
}
#endif
