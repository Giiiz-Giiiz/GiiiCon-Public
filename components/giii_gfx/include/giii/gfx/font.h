/*
 * Bitmap fonts (GFT1, see tools/src/giii_tools/font.py) and text rendering.
 * Fonts form a fallback chain: the built-in 12 px Japanese/Latin font lives in
 * flash so recovery screens never depend on the SD card; asset packages can
 * put larger or nicer fonts in front of it. Missing glyphs draw a visible box.
 */
#pragma once

#include "giii/gfx/canvas.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct giii_font {
    const uint8_t *data;
    size_t len;
    uint32_t count;
    uint8_t height;
    uint8_t ascent;
    const uint8_t *table;
    const uint8_t *bitmaps;
    uint32_t bitmap_len;
    const struct giii_font *fallback;
} giii_font_t;

/* Validates the whole font (header, sorted table, every offset/size in range). */
giii_err_t giii_font_load(giii_font_t *f, const uint8_t *data, size_t len);
/* Built-in font embedded in the firmware / host test binary. */
const giii_font_t *giii_font_builtin(void);
/* Native 16 px Japanese/Latin font for moderate accessibility enlargement. */
const giii_font_t *giii_font_builtin_large(void);

typedef struct {
    const uint8_t *bits;
    uint8_t advance;
    uint8_t height;
    const giii_font_t *font;
} giii_glyph_t;

bool giii_font_glyph(const giii_font_t *f, uint32_t cp, giii_glyph_t *out);

/* Decodes one UTF-8 code point; invalid sequences yield U+FFFD and advance one byte. */
uint32_t giii_utf8_next(const char **s, const char *end);

typedef struct {
    const giii_font_t *font;
    giii_color_t color;
    int16_t line_gap;
    bool wrap; /* break lines to fit the box width */
} giii_text_style_t;

/* Width in pixels of a single line (stops at '\n'). */
int giii_text_width(const giii_font_t *f, const char *s, size_t len);
/* Height giii_draw_text needs for `s` wrapped at `width` (same line breaking). */
int giii_text_height(const giii_font_t *f, int width, int line_gap, const char *s, size_t len);
/* Draws text in `box`, wrapping if requested; returns the height used. Clipped to box. */
int giii_draw_text(giii_canvas_t *c, giii_rect_t box, const giii_text_style_t *st, const char *s,
                   size_t len);

#ifdef __cplusplus
}
#endif
