#include <string.h>

#include "giii/gfx/font.h"

extern const uint8_t giii_font_builtin_data[];
extern const size_t giii_font_builtin_len;
extern const uint8_t giii_font_large_data[];
extern const size_t giii_font_large_len;

const giii_font_t *giii_font_builtin(void)
{
    static giii_font_t font;
    static bool loaded;
    if (!loaded) {
        loaded = giii_font_load(&font, giii_font_builtin_data, giii_font_builtin_len) == GIII_OK;
    }
    return loaded ? &font : NULL;
}

const giii_font_t *giii_font_builtin_large(void)
{
    static giii_font_t font;
    static bool loaded;
    if (!loaded) {
        loaded = giii_font_load(&font, giii_font_large_data, giii_font_large_len) == GIII_OK;
    }
    return loaded ? &font : giii_font_builtin();
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

giii_err_t giii_font_load(giii_font_t *f, const uint8_t *data, size_t len)
{
    memset(f, 0, sizeof(*f));
    if (data == NULL || len < 16 || memcmp(data, "GFT1", 4) != 0 || data[4] != 1 || data[7] != 0) {
        return GIII_ERR_CORRUPT;
    }
    uint32_t count = le32(data + 8);
    uint32_t blen = le32(data + 12);
    uint8_t height = data[5];
    if (height == 0 || height > 64 || data[6] > height || count > 70000 ||
        16ull + 8ull * count + blen != len) {
        return GIII_ERR_CORRUPT;
    }
    const uint8_t *table = data + 16;
    uint32_t prev = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t v = le32(table + (size_t)8 * i);
        uint32_t cp = v & 0xFFFFFF;
        uint32_t adv = v >> 24;
        uint32_t off = le32(table + (size_t)8 * i + 4);
        uint64_t need = (uint64_t)((adv + 7) / 8) * height;
        if ((i > 0 && cp <= prev) || adv == 0 || adv > 64 || (uint64_t)off + need > blen) {
            return GIII_ERR_CORRUPT; /* a broken font must not read outside its buffer */
        }
        prev = cp;
    }
    f->data = data;
    f->len = len;
    f->count = count;
    f->height = height;
    f->ascent = data[6];
    f->table = table;
    f->bitmaps = table + 8ull * count;
    f->bitmap_len = blen;
    return GIII_OK;
}

static bool lookup(const giii_font_t *f, uint32_t cp, giii_glyph_t *out)
{
    uint32_t lo = 0, hi = f->count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint32_t v = le32(f->table + (size_t)8 * mid);
        uint32_t c = v & 0xFFFFFF;
        if (c == cp) {
            out->advance = (uint8_t)(v >> 24);
            out->height = f->height;
            out->bits = f->bitmaps + le32(f->table + (size_t)8 * mid + 4);
            out->font = f;
            return true;
        }
        if (c < cp) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return false;
}

bool giii_font_glyph(const giii_font_t *f, uint32_t cp, giii_glyph_t *out)
{
    for (const giii_font_t *x = f; x != NULL; x = x->fallback) {
        if (lookup(x, cp, out)) {
            return true;
        }
    }
    return false;
}

uint32_t giii_utf8_next(const char **ps, const char *end)
{
    const unsigned char *s = (const unsigned char *)*ps;
    const unsigned char *e = (const unsigned char *)end;
    if (s >= e) {
        return 0;
    }
    unsigned char c = *s;
    int n;
    uint32_t cp;
    if (c < 0x80) {
        *ps = (const char *)(s + 1);
        return c;
    } else if ((c & 0xE0) == 0xC0) {
        n = 2;
        cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
        n = 3;
        cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
        n = 4;
        cp = c & 0x07;
    } else {
        *ps = (const char *)(s + 1);
        return 0xFFFD;
    }
    if (e - s < n) {
        *ps = (const char *)(s + 1);
        return 0xFFFD;
    }
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            *ps = (const char *)(s + 1);
            return 0xFFFD;
        }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    static const uint32_t min[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < min[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        *ps = (const char *)(s + 1);
        return 0xFFFD;
    }
    *ps = (const char *)(s + n);
    return cp;
}

/* Advance of a glyph, or of the replacement box for a missing one. */
static int advance(const giii_font_t *f, uint32_t cp, giii_glyph_t *g, bool *found)
{
    *found = giii_font_glyph(f, cp, g);
    if (*found) {
        return g->advance;
    }
    return cp < 0x2E80 ? f->height / 2 : f->height; /* half / full width box */
}

int giii_text_width(const giii_font_t *f, const char *s, size_t len)
{
    const char *end = s + len;
    int w = 0;
    while (s < end) {
        uint32_t cp = giii_utf8_next(&s, end);
        if (cp == '\n') {
            break;
        }
        giii_glyph_t g;
        bool found;
        w += advance(f, cp, &g, &found);
    }
    return w;
}

/* Characters that must not start a line (minimal kinsoku). */
static bool no_line_start(uint32_t cp)
{
    static const uint32_t list[] = {0x3001, 0x3002, 0xFF0C, 0xFF0E, 0x30FC, 0x300D, 0x300F,
                                    0xFF09, 0x3063, 0x3083, 0x3085, 0x3087, 0x30C3, 0x30E3,
                                    0x30E5, 0x30E7, ',',    '.',    ')',    '!',    '?'};
    for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
        if (list[i] == cp) {
            return true;
        }
    }
    return false;
}

static bool is_space(uint32_t cp)
{
    return cp == ' ' || cp == 0x3000;
}

/* CJK text may break between any two characters; Latin words break at spaces. */
static bool breakable_after(uint32_t cp)
{
    return is_space(cp) || cp >= 0x2E80;
}

/* Where the line starting at `s` ends (wrapping at `width` when asked). */
static const char *fit_line(const giii_font_t *f, const char *s, const char *end, int width,
                            bool wrap)
{
    const char *p = s;
    const char *line_end = s;
    const char *last_break = NULL;
    int w = 0;
    while (p < end) {
        const char *before = p;
        uint32_t cp = giii_utf8_next(&p, end);
        if (cp == '\n') {
            line_end = before;
            break;
        }
        giii_glyph_t g;
        bool found;
        int a = advance(f, cp, &g, &found);
        if (wrap && w + a > width && line_end > s) {
            const char *q = before;
            uint32_t next = giii_utf8_next(&q, end);
            if (last_break != NULL && !breakable_after(next) && !(next >= 0x2E80)) {
                line_end = last_break; /* break the Latin word at the last space */
            } else if (no_line_start(next)) {
                line_end = p; /* keep the closing mark with the previous line */
            }
            break;
        }
        w += a;
        line_end = p;
        if (breakable_after(cp)) {
            last_break = p;
        }
    }
    if (line_end == s && p < end && s < end) {
        giii_utf8_next(&line_end, end); /* always make progress */
    }
    return line_end;
}

/* The next line starts past the newline / break space that ended this one. */
static const char *next_line(const char *line_end, const char *end)
{
    if (line_end < end) {
        const char *q = line_end;
        uint32_t cp = giii_utf8_next(&q, end);
        if (cp == '\n' || is_space(cp)) {
            return q;
        }
    }
    return line_end;
}

int giii_text_height(const giii_font_t *f, int width, int line_gap, const char *s, size_t len)
{
    f = f != NULL ? f : giii_font_builtin();
    if (f == NULL || width <= 0) {
        return 0;
    }
    const char *end = s + len;
    int lines = 0;
    while (s < end) {
        s = next_line(fit_line(f, s, end, width, true), end);
        lines++;
    }
    return lines == 0 ? 0 : lines * (f->height + line_gap);
}

int giii_draw_text(giii_canvas_t *c, giii_rect_t box, const giii_text_style_t *st, const char *s,
                   size_t len)
{
    const giii_font_t *f = st->font != NULL ? st->font : giii_font_builtin();
    if (f == NULL || giii_rect_empty(box)) {
        return 0;
    }
    giii_rect_t saved = c->clip;
    giii_rect_t clip;
    giii_rect_intersect(saved, box, &clip);
    c->clip = clip;
    const char *end = s + len;
    int line_h = f->height + st->line_gap;
    int y = box.y;
    while (s < end && y < box.y + box.h) {
        const char *line_end = fit_line(f, s, end, box.w, st->wrap);
        /* Draw the line. */
        int x = box.x;
        for (const char *q = s; q < line_end;) {
            uint32_t cp = giii_utf8_next(&q, line_end);
            giii_glyph_t g;
            bool found;
            int a = advance(f, cp, &g, &found);
            if (found) {
                giii_draw_bitmap1(c, x, y + (f->ascent - g.font->ascent), g.bits, g.advance,
                                  g.height, st->color);
            } else if (!is_space(cp)) {
                giii_draw_rect(c,
                               (giii_rect_t){(int16_t)(x + 1), (int16_t)(y + 1), (int16_t)(a - 2),
                                             (int16_t)(f->height - 2)},
                               st->color);
            }
            x += a;
        }
        s = next_line(line_end, end);
        y += line_h;
    }
    c->clip = saved;
    return y - box.y;
}
