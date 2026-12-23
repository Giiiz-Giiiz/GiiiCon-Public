#include "giii/theme.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/gfx/image.h"
#include "giii/json.h"

#define MAX_TOKS 160

static const char *const COLOR_KEYS[GIII_TC_COUNT] = {"background",  "surface", "text", "subtext",
                                                      "accent",      "danger",  "on",   "button",
                                                      "button_text", "focus"};
static const char *const ICON_KEYS[GIII_SH_EXTENSION + 1] = {"app",    "theme", "profile",
                                                             "widget", "asset", "extension"};
static const char *const SOUND_KEYS[GIII_UI_SOUNDS] = {"tap", "back", "notify"};

/* --- contrast ------------------------------------------------------------------------------ */

static float lin(unsigned c8)
{
    float c = (float)c8 / 255.0f;
    return c <= 0.03928f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static float luminance(uint16_t c)
{
    unsigned r = (c >> 11) & 31u, g = (c >> 5) & 63u, b = c & 31u;
    return 0.2126f * lin(r * 255u / 31u) + 0.7152f * lin(g * 255u / 63u) +
           0.0722f * lin(b * 255u / 31u);
}

uint32_t giii_contrast_x100(uint16_t a, uint16_t b)
{
    float la = luminance(a), lb = luminance(b);
    float hi = la > lb ? la : lb, lo = la > lb ? lb : la;
    return (uint32_t)(100.0f * (hi + 0.05f) / (lo + 0.05f) + 0.5f);
}

/* black or white, whichever reads better on `bg` */
static uint16_t best_on(uint16_t bg)
{
    return giii_contrast_x100(0xFFFF, bg) >= giii_contrast_x100(0x0000, bg) ? 0xFFFF : 0x0000;
}

/* --- parsing ------------------------------------------------------------------------------ */

typedef struct {
    giii_json_t j;
    char *why;
    size_t why_len;
} ctx_t;

static giii_err_t bad(ctx_t *c, giii_err_t e, const char *fmt, const char *a, unsigned n)
{
    char msg[160];
    (void)snprintf(msg, sizeof(msg), fmt, a, n);
    (void)snprintf(c->why, c->why_len, "theme.json: %s", msg);
    return e;
}

/* Every key of object `obj` must be one of `keys`. */
static giii_err_t only(ctx_t *c, int obj, const char *where, const char *const *keys, size_t n)
{
    if (obj < 0 || c->j.toks[obj].type != GIII_JSON_OBJECT) {
        return bad(c, GIII_ERR_INVALID_ARG, "%s must be an object%.0u", where, 0);
    }
    int t = obj + 1;
    for (uint32_t k = 0; k < c->j.toks[obj].count; k++) {
        bool ok = false;
        for (size_t i = 0; i < n && !ok; i++) {
            ok = giii_json_eq(&c->j, t, keys[i]);
        }
        if (!ok) {
            char key[48] = "";
            (void)giii_json_str(&c->j, t, key, sizeof(key));
            char msg[96];
            (void)snprintf(msg, sizeof(msg), "%s.%s", where, key);
            return bad(c, GIII_ERR_INVALID_ARG,
                       "unknown key %s (code and scripts are not part of "
                       "a theme)%.0u",
                       msg, 0);
        }
        t = (int)c->j.toks[t + 1].next;
    }
    return GIII_OK;
}

static giii_err_t get_u32(ctx_t *c, int obj, const char *key, uint32_t lo, uint32_t hi,
                          uint32_t *out)
{
    int t = giii_json_find(&c->j, obj, key);
    if (t < 0) {
        return GIII_ERR_NOT_FOUND;
    }
    uint32_t v = 0;
    if (giii_json_u32(&c->j, t, &v) != GIII_OK || v < lo || v > hi) {
        char msg[64];
        (void)snprintf(msg, sizeof(msg), "%s must be %u..", key, (unsigned)lo);
        return bad(c, GIII_ERR_INVALID_ARG, "%s%u", msg, hi);
    }
    *out = v;
    return GIII_OK;
}

static bool path_ok(const char *p)
{
    const char *s = p;
    if (strncmp(s, "asset:", 6) == 0) {
        s += 6;
        if (strchr(s, '/') == NULL) {
            return false;
        }
    }
    if (*s == '\0' || *s == '/' || strstr(s, "..") != NULL || strstr(s, "//") != NULL) {
        return false;
    }
    for (; *s; s++) {
        char ch = *s;
        bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                  (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-' || ch == '/';
        if (!ok) {
            return false;
        }
    }
    return true;
}

static giii_err_t get_path(ctx_t *c, int tok, const char *key, char out[GIII_THEME_PATH])
{
    if (tok < 0) {
        return GIII_OK;
    }
    if (c->j.toks[tok].type != GIII_JSON_STRING ||
        giii_json_str(&c->j, tok, out, GIII_THEME_PATH) != GIII_OK || !path_ok(out)) {
        out[0] = '\0';
        return bad(c, GIII_ERR_INVALID_ARG,
                   "%s must be a file in the package (letters, digits, . _ - /) or "
                   "asset:<package>/<file>%.0u",
                   key, 0);
    }
    return GIII_OK;
}

static giii_err_t get_color(ctx_t *c, int tok, const char *key, uint16_t *out)
{
    char s[16];
    unsigned r, g, b;
    char tail;
    if (c->j.toks[tok].type != GIII_JSON_STRING ||
        giii_json_str(&c->j, tok, s, sizeof(s)) != GIII_OK || strlen(s) != 7 || s[0] != '#' ||
        sscanf(s + 1, "%2x%2x%2x%c", &r, &g, &b, &tail) != 3) {
        return bad(c, GIII_ERR_INVALID_ARG, "colors.%s must be \"#rrggbb\"%.0u", key, 0);
    }
    *out = giii_rgb((uint8_t)r, (uint8_t)g, (uint8_t)b);
    return GIII_OK;
}

/* an optional whole number in lo..hi: absent leaves *out as it is */
static giii_err_t opt_u8(ctx_t *c, int obj, const char *key, uint32_t lo, uint32_t hi, uint8_t *out)
{
    uint32_t v = 0;
    giii_err_t e = get_u32(c, obj, key, lo, hi, &v);
    if (e == GIII_OK) {
        *out = (uint8_t)v;
    }
    return e == GIII_ERR_NOT_FOUND ? GIII_OK : e;
}

/* an optional string out of `names`: its index into *out */
static giii_err_t opt_enum(ctx_t *c, int obj, const char *key, const char *const *names, int n,
                           const char *rule, uint8_t *out)
{
    int t = giii_json_find(&c->j, obj, key);
    if (t < 0) {
        return GIII_OK;
    }
    for (int i = 0; i < n; i++) {
        if (giii_json_eq(&c->j, t, names[i])) {
            *out = (uint8_t)i;
            return GIII_OK;
        }
    }
    return bad(c, GIII_ERR_INVALID_ARG, "%s%.0u", rule, 0);
}

#define STEP(x)                                                                                    \
    do {                                                                                           \
        err = (x);                                                                                 \
        if (err != GIII_OK) {                                                                      \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

static giii_err_t contrast(ctx_t *c, const giii_theme_t *t, int fg, int bg, uint32_t need)
{
    uint32_t got = giii_contrast_x100(t->color[fg], t->color[bg]);
    if (got >= need) {
        return GIII_OK;
    }
    char msg[120];
    (void)snprintf(msg, sizeof(msg), "%s on %s has contrast %u.%02u; at least %u.%02u is needed",
                   COLOR_KEYS[fg], COLOR_KEYS[bg], (unsigned)(got / 100), (unsigned)(got % 100),
                   (unsigned)(need / 100), (unsigned)(need % 100));
    return bad(c, GIII_ERR_INVALID_ARG, "%s (unreadable)%.0u", msg, 0);
}

static void fill_colors(giii_theme_t *t, const bool given[GIII_TC_COUNT])
{
    /* colours the author left out follow the ones given, so they stay readable */
    if (!given[GIII_TC_SURFACE] && given[GIII_TC_BACKGROUND]) {
        t->color[GIII_TC_SURFACE] = t->color[GIII_TC_BACKGROUND];
    }
    if (!given[GIII_TC_TEXT]) {
        t->color[GIII_TC_TEXT] = best_on(t->color[GIII_TC_BACKGROUND]);
    }
    if (!given[GIII_TC_SUBTEXT]) {
        t->color[GIII_TC_SUBTEXT] =
            giii_blend(t->color[GIII_TC_BACKGROUND], t->color[GIII_TC_TEXT], 200);
    }
    if (!given[GIII_TC_BUTTON] && given[GIII_TC_ACCENT]) {
        t->color[GIII_TC_BUTTON] = t->color[GIII_TC_ACCENT];
    }
    if (!given[GIII_TC_FOCUS] && given[GIII_TC_ACCENT]) {
        t->color[GIII_TC_FOCUS] = t->color[GIII_TC_ACCENT];
    }
    if (!given[GIII_TC_FOCUS] &&
        giii_contrast_x100(t->color[GIII_TC_FOCUS], t->color[GIII_TC_BACKGROUND]) < 300) {
        /* the built-in orange does not show on every background: the text colour does */
        t->color[GIII_TC_FOCUS] = t->color[GIII_TC_TEXT];
    }
    if (!given[GIII_TC_BUTTON_TEXT]) {
        t->color[GIII_TC_BUTTON_TEXT] = best_on(t->color[GIII_TC_BUTTON]);
    }
}

/* before #23 a theme was {"accent": "#rrggbb"}: still read, as schema 0 */
static giii_err_t parse_legacy(ctx_t *c, giii_theme_t *t)
{
    static const char *const LEGACY[] = {"accent", "$comment"};
    if (only(c, 0, "theme", LEGACY, 2) != GIII_OK) {
        return bad(c, GIII_ERR_INVALID_ARG, "%s is required (1)%.0u", "schema", 0);
    }
    int a = giii_json_find(&c->j, 0, "accent");
    if (a >= 0) {
        giii_err_t e = get_color(c, a, "accent", &t->color[GIII_TC_ACCENT]);
        if (e != GIII_OK) {
            return e;
        }
    }
    t->color[GIII_TC_BUTTON] = t->color[GIII_TC_FOCUS] = t->color[GIII_TC_ACCENT];
    t->color[GIII_TC_BUTTON_TEXT] = best_on(t->color[GIII_TC_BUTTON]);
    return contrast(c, t, GIII_TC_FOCUS, GIII_TC_BACKGROUND, 300);
}

static giii_err_t parse_colors(ctx_t *c, giii_theme_t *t)
{
    bool given[GIII_TC_COUNT] = {false};
    int o = giii_json_find(&c->j, 0, "colors");
    if (o >= 0) {
        giii_err_t e = only(c, o, "colors", COLOR_KEYS, GIII_TC_COUNT);
        for (int i = 0; e == GIII_OK && i < GIII_TC_COUNT; i++) {
            int v = giii_json_find(&c->j, o, COLOR_KEYS[i]);
            given[i] = v >= 0;
            e = v >= 0 ? get_color(c, v, COLOR_KEYS[i], &t->color[i]) : GIII_OK;
        }
        if (e != GIII_OK) {
            return e;
        }
    }
    fill_colors(t, given);
    return GIII_OK;
}

/* an object of file paths keyed by `keys` */
static giii_err_t parse_files(ctx_t *c, const char *where, const char *const *keys, int n,
                              char (*out)[GIII_THEME_PATH])
{
    int o = giii_json_find(&c->j, 0, where);
    if (o < 0) {
        return GIII_OK;
    }
    giii_err_t e = only(c, o, where, keys, (size_t)n);
    for (int i = 0; e == GIII_OK && i < n; i++) {
        e = get_path(c, giii_json_find(&c->j, o, keys[i]), keys[i], out[i]);
    }
    return e;
}

static giii_err_t parse_shape(ctx_t *c, giii_theme_t *t)
{
    static const char *const SPACING[] = {"row", "padding"};
    static const char *const TYPO[] = {"font"};
    static const char *const ANIM[] = {"transition", "ms"};
    static const char *const LAYOUT[] = {"home", "separators"};
    static const char *const TRANSITIONS[] = {"none", "slide"};
    static const char *const HOMES[] = {"list", "grid", "large"};
    giii_err_t err = GIII_OK;
    int o = giii_json_find(&c->j, 0, "spacing");
    if (o >= 0) {
        STEP(only(c, o, "spacing", SPACING, 2));
        STEP(opt_u8(c, o, "row", 28, 56, &t->row));
        STEP(opt_u8(c, o, "padding", 4, 16, &t->pad));
    }
    STEP(opt_u8(c, 0, "corner", 0, 10, &t->corner));
    o = giii_json_find(&c->j, 0, "typography");
    if (o >= 0) {
        STEP(only(c, o, "typography", TYPO, 1));
        STEP(get_path(c, giii_json_find(&c->j, o, "font"), "typography.font", t->font));
    }
    STEP(get_path(c, giii_json_find(&c->j, 0, "wallpaper"), "wallpaper", t->wallpaper));
    o = giii_json_find(&c->j, 0, "animation");
    if (o >= 0) {
        uint32_t ms = 0;
        STEP(only(c, o, "animation", ANIM, 2));
        STEP(opt_enum(c, o, "transition", TRANSITIONS, 2,
                      "animation.transition must be \"none\" or \"slide\"", &t->transition));
        /* a huge animation is refused: it would make the shell feel stuck */
        err = get_u32(c, o, "ms", 0, 400, &ms);
        if (err != GIII_OK && err != GIII_ERR_NOT_FOUND) {
            goto out;
        }
        t->anim_ms = (uint16_t)ms;
        err = GIII_OK;
    }
    o = giii_json_find(&c->j, 0, "layout");
    if (o >= 0) {
        STEP(only(c, o, "layout", LAYOUT, 2));
        STEP(opt_enum(c, o, "home", HOMES, 3, "layout.home must be list, grid or large", &t->home));
        int sp = giii_json_find(&c->j, o, "separators");
        if (sp >= 0 && giii_json_bool(&c->j, sp, &t->separators) != GIII_OK) {
            err = bad(c, GIII_ERR_INVALID_ARG, "%s must be true or false%.0u", "layout.separators",
                      0);
        }
    }
out:
    return err;
}

/* readable or refused */
static giii_err_t readable(ctx_t *c, const giii_theme_t *t)
{
    static const struct {
        uint8_t fg, bg;
        uint16_t need;
    } k[] = {{GIII_TC_TEXT, GIII_TC_BACKGROUND, 450},    {GIII_TC_TEXT, GIII_TC_SURFACE, 450},
             {GIII_TC_SUBTEXT, GIII_TC_BACKGROUND, 300}, {GIII_TC_BUTTON_TEXT, GIII_TC_BUTTON, 450},
             {GIII_TC_FOCUS, GIII_TC_BACKGROUND, 300},   {GIII_TC_DANGER, GIII_TC_BACKGROUND, 300}};
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        giii_err_t e = contrast(c, t, k[i].fg, k[i].bg, k[i].need);
        if (e != GIII_OK) {
            return e;
        }
    }
    return GIII_OK;
}

giii_err_t giii_theme_parse(const char *json, size_t len, giii_theme_t *t, char *why,
                            size_t why_len)
{
    static const char *const TOP[] = {"schema",     "colors", "spacing",   "corner",
                                      "typography", "icons",  "wallpaper", "sounds",
                                      "animation",  "layout", "$comment"};
    memset(t, 0, sizeof(*t));
    giii_shell_style_t d;
    giii_shell_default_style(&d);
    const uint16_t defaults[GIII_TC_COUNT] = {d.bg,     d.surface, d.fg,     d.sub,       d.accent,
                                              d.danger, d.on,      d.button, d.button_fg, d.focus};
    memcpy(t->color, defaults, sizeof(defaults));
    t->row = d.row_h;
    t->pad = d.pad;
    ctx_t c = {.why = why, .why_len = why_len};
    if (len > GIII_THEME_JSON_MAX) {
        return bad(&c, GIII_ERR_NO_SPACE, "%s is over %u bytes", "theme.json", GIII_THEME_JSON_MAX);
    }
    giii_json_tok_t *toks = malloc(sizeof(giii_json_tok_t) * MAX_TOKS);
    if (toks == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = GIII_OK;
    if (giii_json_parse(&c.j, json, len, toks, MAX_TOKS, 4) != GIII_OK) {
        err = bad(&c, GIII_ERR_CORRUPT, "%s is not valid JSON (byte %u)", "theme.json",
                  (unsigned)c.j.error_at);
        goto out;
    }
    if (giii_json_find(&c.j, 0, "schema") < 0) {
        err = parse_legacy(&c, t);
        goto out;
    }
    STEP(only(&c, 0, "theme", TOP, sizeof(TOP) / sizeof(TOP[0])));
    if (get_u32(&c, 0, "schema", 1, 0xFFFFFFFFu, &t->schema) != GIII_OK) {
        err = bad(&c, GIII_ERR_INVALID_ARG, "%s must be a whole number from 1%.0u", "schema", 0);
        goto out;
    }
    if (t->schema > GIII_THEME_SCHEMA) {
        err = bad(&c, GIII_ERR_INCOMPATIBLE, "%s %u is newer than this OS reads: update the OS",
                  "schema", t->schema);
        goto out;
    }
    STEP(parse_colors(&c, t));
    STEP(parse_shape(&c, t));
    STEP(parse_files(&c, "icons", ICON_KEYS, GIII_SH_EXTENSION + 1, t->icons));
    STEP(parse_files(&c, "sounds", SOUND_KEYS, GIII_UI_SOUNDS, t->sounds));
    STEP(readable(&c, t));
out:
    free(toks);
    return err;
}

/* --- assets ---------------------------------------------------------------------------------- */

static void warn(giii_theme_loaded_t *L, const char *what, const char *path, const char *why)
{
    if (L->warn.n < GIII_THEME_WARN) {
        (void)snprintf(L->warn.msg[L->warn.n++], sizeof(L->warn.msg[0]),
                       "%s %.40s: %.48s; the built-in one is used", what, path, why);
    }
}

static uint16_t *load_image(giii_theme_loaded_t *L, const giii_theme_files_t *f, const char *path,
                            int16_t max_w, int16_t max_h, int16_t *w, int16_t *h, const char *what)
{
    uint8_t *data = NULL;
    size_t len = 0;
    char why[96] = "";
    uint16_t *px = NULL;
    giii_err_t e = f->read(f->ctx, path, (size_t)max_w * (size_t)max_h * 4u + 1024u, &data, &len);
    if (e != GIII_OK) {
        warn(L, what, path, e == GIII_ERR_NO_SPACE ? "too large" : "missing");
        return NULL;
    }
    e = giii_bmp_size(data, len, w, h, why, sizeof(why));
    size_t bytes = (size_t)*w * (size_t)*h * 2u;
    if (e == GIII_OK && (*w > max_w || *h > max_h)) {
        (void)snprintf(why, sizeof(why), "%dx%d is over %dx%d", *w, *h, max_w, max_h);
        e = GIII_ERR_NO_SPACE;
    } else if (e == GIII_OK && L->bytes + bytes > GIII_THEME_BUDGET) {
        (void)snprintf(why, sizeof(why), "over the theme's memory budget");
        e = GIII_ERR_NO_SPACE;
    }
    if (e == GIII_OK) {
        px = f->alloc != NULL ? f->alloc(bytes) : malloc(bytes);
        e = px != NULL ? giii_bmp_decode(data, len, px, bytes / 2u, w, h, why, sizeof(why))
                       : GIII_ERR_NO_MEM;
    }
    free(data);
    if (e != GIII_OK) {
        free(px);
        warn(L, what, path, why[0] ? why : "unreadable");
        return NULL;
    }
    L->bytes += bytes;
    return px;
}

giii_err_t giii_theme_load(giii_theme_loaded_t *L, const char *json, size_t len,
                           const giii_theme_files_t *files, char *why, size_t why_len)
{
    memset(L, 0, sizeof(*L));
    giii_err_t err = giii_theme_parse(json, len, &L->t, why, why_len);
    if (err != GIII_OK) {
        return err;
    }
    if (L->t.font[0]) {
        size_t n = 0;
        giii_err_t e = files->read(files->ctx, L->t.font, GIII_THEME_FONT_MAX, &L->font_data, &n);
        if (e == GIII_OK && L->bytes + n <= GIII_THEME_BUDGET &&
            giii_font_load(&L->font, L->font_data, n) == GIII_OK && L->font.height >= 8 &&
            L->font.height <= 32) {
            L->font.fallback = giii_font_builtin(); /* glyphs it lacks: the built-in ones */
            L->has_font = true;
            L->bytes += n;
        } else {
            warn(L, "font", L->t.font,
                 e != GIII_OK ? "missing or too large" : "broken or not 8..32 px");
            free(L->font_data);
            L->font_data = NULL;
        }
    }
    if (L->t.wallpaper[0]) {
        L->wall =
            load_image(L, files, L->t.wallpaper, 320, 240, &L->wall_w, &L->wall_h, "wallpaper");
    }
    for (int i = 0; i <= GIII_SH_EXTENSION; i++) {
        if (L->t.icons[i][0]) {
            L->icon[i] = load_image(L, files, L->t.icons[i], GIII_THEME_ICON_MAX,
                                    GIII_THEME_ICON_MAX, &L->icon_w[i], &L->icon_h[i], "icon");
        }
    }
    for (int i = 0; i < GIII_UI_SOUNDS; i++) {
        if (!L->t.sounds[i][0]) {
            continue;
        }
        size_t n = 0;
        char w[96] = "missing or over 64 KB";
        giii_err_t e =
            files->read(files->ctx, L->t.sounds[i], GIII_THEME_SOUND_MAX, &L->sound_data[i], &n);
        if (e == GIII_OK && L->bytes + n > GIII_THEME_BUDGET) {
            (void)snprintf(w, sizeof(w), "over the theme's memory budget");
            e = GIII_ERR_NO_SPACE;
        }
        if (e == GIII_OK) {
            e = giii_wav_parse(L->sound_data[i], n, &L->sound[i], w, sizeof(w));
        }
        if (e != GIII_OK) {
            warn(L, "sound", L->t.sounds[i], w);
            free(L->sound_data[i]);
            L->sound_data[i] = NULL;
        } else {
            L->bytes += n;
        }
    }
    return GIII_OK;
}

void giii_theme_free(giii_theme_loaded_t *L)
{
    free(L->font_data);
    free(L->wall);
    for (int i = 0; i <= GIII_SH_EXTENSION; i++) {
        free(L->icon[i]);
    }
    for (int i = 0; i < GIII_UI_SOUNDS; i++) {
        free(L->sound_data[i]);
    }
    memset(L, 0, sizeof(*L));
}

void giii_theme_style(const giii_theme_loaded_t *L, giii_shell_style_t *out)
{
    giii_shell_default_style(out);
    const giii_theme_t *t = &L->t;
    out->bg = t->color[GIII_TC_BACKGROUND];
    out->surface = t->color[GIII_TC_SURFACE];
    out->fg = t->color[GIII_TC_TEXT];
    out->sub = t->color[GIII_TC_SUBTEXT];
    out->accent = t->color[GIII_TC_ACCENT];
    out->danger = t->color[GIII_TC_DANGER];
    out->on = t->color[GIII_TC_ON];
    out->button = t->color[GIII_TC_BUTTON];
    out->button_fg = t->color[GIII_TC_BUTTON_TEXT];
    out->focus = t->color[GIII_TC_FOCUS];
    out->row_h = t->row;
    out->pad = t->pad;
    out->radius = t->corner;
    out->home = t->home;
    out->separators = t->separators;
    out->transition = t->transition;
    out->anim_ms = t->anim_ms;
    out->font = L->has_font ? &L->font : NULL;
    out->wallpaper = (giii_shell_image_t){L->wall, L->wall_w, L->wall_h};
    for (int i = 0; i <= GIII_SH_EXTENSION; i++) {
        out->icons[i] = (giii_shell_image_t){L->icon[i], L->icon_w[i], L->icon_h[i]};
    }
}
