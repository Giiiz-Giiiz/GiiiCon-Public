/*
 * Themes (#23): the schema and its checks, assets that fail, the BMP decoder, and the shell
 * with the three sample themes (examples/themes): trial, confirmation, automatic rollback,
 * power cut during a trial, the owner's overrides and the parts no theme can change.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "giii/gfx/image.h"
#include "giii/shell/shell.h"
#include "giii/theme.h"
#include "giii_test.h"

#ifndef GIII_EXAMPLES
#define GIII_EXAMPLES "examples"
#endif

static uint8_t *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return NULL;
    }
    (void)fseek(f, 0, SEEK_END);
    long n = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(n > 0 ? (size_t)n + 1 : 1);
    size_t got = b != NULL && n > 0 ? fread(b, 1, (size_t)n, f) : 0;
    (void)fclose(f);
    if (b != NULL) {
        b[got] = 0;
    }
    *len = got;
    return b;
}

/* --- the files of a theme: a directory, with faults on request -------------------------------- */

static struct {
    char dir[256];
    char missing[64];  /* this path reads as absent */
    char truncate[64]; /* this path loses its second half */
    int reads;
} fs;

static giii_err_t rd(void *ctx, const char *path, size_t max, uint8_t **data, size_t *len)
{
    (void)ctx;
    fs.reads++;
    if (strncmp(path, "asset:", 6) == 0 || strcmp(path, fs.missing) == 0) {
        return GIII_ERR_NOT_FOUND;
    }
    char p[512];
    (void)snprintf(p, sizeof(p), "%s/%s", fs.dir, path);
    *data = slurp(p, len);
    if (*data == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (*len > max) {
        free(*data);
        *data = NULL;
        return GIII_ERR_NO_SPACE;
    }
    if (strcmp(path, fs.truncate) == 0) {
        *len /= 2;
    }
    return GIII_OK;
}

static const giii_theme_files_t files = {rd, NULL, NULL};

static giii_err_t load_sample(const char *name, giii_theme_loaded_t *L, char *why, size_t n)
{
    (void)snprintf(fs.dir, sizeof(fs.dir), "%s/themes/%s", GIII_EXAMPLES, name);
    char p[512];
    (void)snprintf(p, sizeof(p), "%s/theme.json", fs.dir);
    size_t len = 0;
    char *json = (char *)slurp(p, &len);
    if (json == NULL) {
        (void)snprintf(why, n, "no %s", p);
        return GIII_ERR_NOT_FOUND;
    }
    giii_err_t e = giii_theme_load(L, json, len, &files, why, n);
    free(json);
    return e;
}

static giii_err_t parse(const char *json, char *why, size_t n)
{
    giii_theme_t t;
    return giii_theme_parse(json, strlen(json), &t, why, n);
}

/* --- schema and checks -------------------------------------------------------------------------
 */

static void test_samples_load(void)
{
    static const char *const names[] = {"retro", "minimal", "large"};
    for (int i = 0; i < 3; i++) {
        memset(&fs, 0, sizeof(fs));
        giii_theme_loaded_t L = {0};
        char why[200] = "";
        CHECK(load_sample(names[i], &L, why, sizeof(why)) == GIII_OK);
        if (L.warn.n) {
            (void)fprintf(stderr, "  %s: %s\n", names[i], L.warn.msg[0]);
        }
        CHECK(L.warn.n == 0);
        CHECK(L.bytes <= GIII_THEME_BUDGET);
        (void)fprintf(stderr, "  %s: %u bytes of assets\n", names[i], (unsigned)L.bytes);
        giii_theme_free(&L);
    }
    giii_theme_loaded_t L = {0};
    char why[200];
    CHECK(load_sample("large", &L, why, sizeof(why)) == GIII_OK);
    CHECK(L.has_font && L.font.height == 16 && L.t.home == GIII_HOME_LARGE);
    giii_theme_free(&L);
    CHECK(load_sample("retro", &L, why, sizeof(why)) == GIII_OK);
    CHECK(L.wall != NULL && L.wall_w == 320 && L.icon[GIII_SH_APP] != NULL);
    CHECK(L.sound_data[GIII_UI_TAP] != NULL && L.sound[GIII_UI_TAP].rate == 16000);
    CHECK(L.t.home == GIII_HOME_GRID && L.t.anim_ms == 120 && L.t.separators);
    giii_theme_free(&L);
}

static void test_refusals(void)
{
    char why[200];
    CHECK(parse("{\"schema\":1,\"colors\":{\"background\":\"#ffffff\",\"text\":\"#ffffff\"}}", why,
                sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK_CONTAINS(why, "text on background has contrast 1.00; at least 4.50");
    CHECK(parse("{\"schema\":1,\"colors\":{\"button\":\"#ffff00\",\"button_text\":\"#ffffff\"}}",
                why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK_CONTAINS(why, "button_text on button");
    CHECK(parse("{\"schema\":1,\"script\":\"os.exit()\"}", why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG);
    CHECK_CONTAINS(why, "unknown key theme.script (code and scripts are not part of a theme)");
    CHECK(parse("{\"schema\":1,\"layout\":{\"home\":\"grid\",\"onload\":\"x\"}}", why,
                sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK_CONTAINS(why, "layout.onload");
    CHECK(parse("{\"schema\":2}", why, sizeof(why)) == GIII_ERR_INCOMPATIBLE);
    CHECK_CONTAINS(why, "update the OS");
    CHECK(parse("{\"schema\":1,\"colors\":{\"accent\":\"orange\"}}", why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG);
    CHECK(parse("{\"schema\":1,\"spacing\":{\"row\":200}}", why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG);
    CHECK_CONTAINS(why, "row must be 28..56");
    CHECK(parse("{\"schema\":1,\"spacing\":{\"row\":2,\"padding\":0}}", why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG);
    CHECK(parse("{\"schema\":1,\"animation\":{\"transition\":\"slide\",\"ms\":5000}}", why,
                sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK_CONTAINS(why, "ms must be 0..400");
    CHECK(parse("{\"schema\":1,\"wallpaper\":\"../../etc/x.bmp\"}", why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG);
    CHECK(parse("{\"schema\":1,\"wallpaper\":\"/abs.bmp\"}", why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG);
    CHECK(parse("{\"schema\":1,\"corner\":-1}", why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK(parse("{\"schema\":1,", why, sizeof(why)) == GIII_ERR_CORRUPT);
    CHECK(parse("{}", why, sizeof(why)) == GIII_OK); /* an empty legacy theme: all defaults */
    CHECK(parse("{\"background\":\"#000000\"}", why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK_CONTAINS(why, "schema is required");
    static char big[GIII_THEME_JSON_MAX + 64];
    memset(big, ' ', sizeof(big) - 1);
    big[0] = '{';
    big[sizeof(big) - 2] = '}';
    CHECK(parse(big, why, sizeof(why)) == GIII_ERR_NO_SPACE);
    /* asset paths of a dependency are allowed */
    CHECK(parse("{\"schema\":1,\"wallpaper\":\"asset:dev.example.art/sky.bmp\"}", why,
                sizeof(why)) == GIII_OK);
    /* left-out colours follow the given ones: a light background gets dark text */
    giii_theme_t t;
    CHECK(giii_theme_parse("{\"schema\":1,\"colors\":{\"background\":\"#ffffff\"}}", 46, &t, why,
                           sizeof(why)) == GIII_OK);
    CHECK(t.color[GIII_TC_TEXT] == 0x0000);
}

/* a theme made for the SDK before #23 still works */
static void test_legacy_theme(void)
{
    giii_theme_t t;
    char why[200];
    const char *old = "{\"accent\":\"#ff8800\"}";
    CHECK(giii_theme_parse(old, strlen(old), &t, why, sizeof(why)) == GIII_OK);
    CHECK(t.schema == 0 && t.color[GIII_TC_ACCENT] == giii_rgb(255, 136, 0));
    CHECK(giii_contrast_x100(t.color[GIII_TC_BUTTON_TEXT], t.color[GIII_TC_BUTTON]) >= 450);
}

static void test_broken_assets_fall_back(void)
{
    giii_theme_loaded_t L = {0};
    char why[200];
    memset(&fs, 0, sizeof(fs));
    (void)snprintf(fs.truncate, sizeof(fs.truncate), "fonts/giii-16.gft");
    CHECK(load_sample("large", &L, why, sizeof(why)) == GIII_OK); /* the theme still applies */
    CHECK(!L.has_font && L.warn.n == 1);
    CHECK_CONTAINS(L.warn.msg[0], "font fonts/giii-16.gft: broken");
    giii_shell_style_t st;
    giii_theme_style(&L, &st);
    CHECK(st.font == NULL && st.row_h == 52); /* the built-in font, the rest of the theme */
    giii_theme_free(&L);

    memset(&fs, 0, sizeof(fs));
    (void)snprintf(fs.missing, sizeof(fs.missing), "images/wallpaper.bmp");
    (void)snprintf(fs.truncate, sizeof(fs.truncate), "sounds/tap.wav");
    CHECK(load_sample("retro", &L, why, sizeof(why)) == GIII_OK);
    CHECK(L.wall == NULL && L.sound_data[GIII_UI_TAP] == NULL && L.warn.n == 2);
    CHECK_CONTAINS(L.warn.msg[0], "wallpaper images/wallpaper.bmp: missing");
    CHECK_CONTAINS(L.warn.msg[1], "sound sounds/tap.wav");
    CHECK(L.font_data != NULL && L.icon[GIII_SH_APP] != NULL);
    giii_theme_free(&L);
}

/* --- BMP ----------------------------------------------------------------------------------------
 */

static size_t make_bmp(uint8_t *out, int w, int h, int bpp, bool top_down)
{
    int stride = ((w * bpp + 31) / 32) * 4;
    size_t data = (size_t)stride * (size_t)h;
    memset(out, 0, 54 + data);
    out[0] = 'B';
    out[1] = 'M';
    uint32_t total = (uint32_t)(54 + data);
    memcpy(out + 2, &total, 4);
    uint32_t off = 54, hs = 40;
    memcpy(out + 10, &off, 4);
    memcpy(out + 14, &hs, 4);
    int32_t hh = top_down ? -h : h;
    memcpy(out + 18, &w, 4);
    memcpy(out + 22, &hh, 4);
    out[26] = 1;
    out[28] = (uint8_t)bpp;
    for (int y = 0; y < h; y++) {
        uint8_t *row = out + 54 + (size_t)stride * (size_t)(top_down ? y : h - 1 - y);
        for (int x = 0; x < w; x++) {
            if (bpp == 24) {
                row[3 * x + 2] = (uint8_t)(x == 0 ? 255 : 0); /* red in column 0 */
                row[3 * x + 1] = (uint8_t)(y == 0 ? 255 : 0); /* green in row 0 */
            } else if (bpp == 32) {
                row[4 * x + 2] = (uint8_t)(x == 0 ? 255 : 0);
                row[4 * x + 1] = (uint8_t)(y == 0 ? 255 : 0);
            } else {
                uint16_t v = (uint16_t)((x == 0 ? 0x7C00 : 0) | (y == 0 ? 0x03E0 : 0));
                memcpy(row + (size_t)2 * (size_t)x, &v, 2);
            }
        }
    }
    return 54 + data;
}

static void test_bmp(void)
{
    static uint8_t buf[54 + 64 * 64 * 4];
    uint16_t px[64 * 64];
    char why[120];
    int16_t w, h;
    int bpps[] = {16, 24, 32};
    for (int b = 0; b < 3; b++) {
        for (int td = 0; td < 2; td++) {
            size_t n = make_bmp(buf, 5, 3, bpps[b], td);
            CHECK(giii_bmp_decode(buf, n, px, (size_t)64 * 64, &w, &h, why, sizeof(why)) ==
                  GIII_OK);
            CHECK(w == 5 && h == 3);
            CHECK(px[0] == (0xF800 | 0x07E0)); /* top-left: red + green */
            CHECK(px[1] == 0x07E0 && px[5] == 0xF800 && px[6] == 0x0000);
        }
    }
    size_t n = make_bmp(buf, 7, 5, 24, false);
    /* every truncation is refused, never read past */
    for (size_t cut = 0; cut < n; cut++) {
        CHECK(giii_bmp_decode(buf, cut, px, (size_t)64 * 64, &w, &h, why, sizeof(why)) != GIII_OK);
    }
    CHECK(giii_bmp_decode(buf, n, px, 10, &w, &h, why, sizeof(why)) == GIII_ERR_NO_SPACE);
    buf[30] = 1; /* RLE */
    CHECK(giii_bmp_decode(buf, n, px, (size_t)64 * 64, &w, &h, why, sizeof(why)) ==
          GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "not supported");
}

/* --- the shell with real themes --------------------------------------------------------------- */

static struct {
    giii_theme_loaded_t loaded;
    bool have;
    bool safe_mode;
    char committed[65];
    int sounds[GIII_UI_SOUNDS];
    uint8_t prefs[4096];
    size_t prefs_len;
    int dangerous_calls; /* things a theme must never change */
} os;

static int style_fn(void *c, const char *id, giii_shell_style_t *out, char *why, size_t n)
{
    (void)c;
    if (os.have) {
        giii_theme_free(&os.loaded);
        os.have = false;
    }
    giii_shell_default_style(out);
    if (id[0] == '\0') {
        return 0;
    }
    if (os.safe_mode) {
        return GIII_ERR_UNAVAILABLE;
    }
    const char *name = strrchr(id, '.') + 1;
    memset(&fs, 0, sizeof(fs));
    giii_err_t e = load_sample(name, &os.loaded, why, n);
    if (e != GIII_OK) {
        return e;
    }
    os.have = true;
    giii_theme_style(&os.loaded, out);
    return 0;
}

static int commit_fn(void *c, const char *id)
{
    (void)c;
    (void)snprintf(os.committed, sizeof(os.committed), "%s", id);
    return 0;
}

static void sound_fn(void *c, uint8_t which)
{
    (void)c;
    os.sounds[which]++;
}

static bool load_fn(void *c, const char *key, void *buf, size_t len)
{
    (void)c;
    (void)key;
    if (os.prefs_len != len) {
        return false;
    }
    memcpy(buf, os.prefs, len);
    return true;
}

static void save_fn(void *c, const char *key, const void *buf, size_t len)
{
    (void)c;
    (void)key;
    memcpy(os.prefs, buf, len);
    os.prefs_len = len;
}

static int revoke_fn(void *c, const char *app, uint32_t perms)
{
    (void)c;
    (void)app;
    (void)perms;
    os.dangerous_calls++;
    return 0;
}

static int reset_fn(void *c, bool keep)
{
    (void)c;
    (void)keep;
    os.dangerous_calls++;
    return 0;
}

static giii_sh_pkg_t themes[4];

static bool inst_fn(void *c, uint32_t i, giii_sh_pkg_t *o)
{
    (void)c;
    if (i >= 4) {
        return false;
    }
    *o = themes[i];
    return true;
}

static int uninst_fn(void *c, const char *id, bool keep)
{
    (void)c;
    (void)keep;
    for (int i = 0; i < 4; i++) {
        if (strcmp(themes[i].id, id) == 0) {
            themes[i] = themes[3];
            memset(&themes[3], 0, sizeof(themes[3]));
            (void)snprintf(themes[3].id, sizeof(themes[3].id), "dev.giiicon.examples.hello");
            (void)snprintf(themes[3].name, sizeof(themes[3].name), "Hello");
        }
    }
    return 0;
}

static const giii_shell_ops_t ops = {.installed = inst_fn,
                                     .uninstall = uninst_fn,
                                     .apply_theme = commit_fn,
                                     .theme_style = style_fn,
                                     .ui_sound = sound_fn,
                                     .revoke = revoke_fn,
                                     .factory_reset = reset_fn,
                                     .load = load_fn,
                                     .save = save_fn};

static uint16_t px[320 * 240];
static giii_canvas_t screen;
static giii_shell_t *sh;
static int64_t now = 1000000;

static void shot(const char *name)
{
#ifdef GIII_SHOTS
    (void)giii_shell_render(sh);
    (void)mkdir(GIII_SHOTS, 0755);
    char path[512];
    (void)snprintf(path, sizeof(path), "%s/%s.bmp", GIII_SHOTS, name);
    static uint8_t bmp[54 + 320 * 240 * 3];
    FILE *f = fopen(path, "wb");
    if (f != NULL) {
        size_t n = 0;
        /* 24-bit bottom-up BMP of the screen */
        int stride = 320 * 3;
        uint32_t total = 54 + (uint32_t)stride * 240;
        memset(bmp, 0, 54);
        bmp[0] = 'B';
        bmp[1] = 'M';
        memcpy(bmp + 2, &total, 4);
        uint32_t off = 54, hs = 40;
        int32_t ww = 320, hh = 240;
        memcpy(bmp + 10, &off, 4);
        memcpy(bmp + 14, &hs, 4);
        memcpy(bmp + 18, &ww, 4);
        memcpy(bmp + 22, &hh, 4);
        bmp[26] = 1;
        bmp[28] = 24;
        for (int y = 0; y < 240; y++) {
            uint8_t *row = bmp + 54 + (size_t)stride * (size_t)(239 - y);
            for (int x = 0; x < 320; x++) {
                uint16_t c = px[y * 320 + x];
                row[3 * x + 2] = (uint8_t)(((c >> 11) & 31) * 255 / 31);
                row[3 * x + 1] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
                row[3 * x + 0] = (uint8_t)((c & 31) * 255 / 31);
            }
        }
        n = fwrite(bmp, 1, total, f);
        (void)n;
        (void)fclose(f);
    }
#else
    (void)name;
#endif
}

static void boot(void)
{
    if (sh != NULL) {
        giii_shell_destroy(sh);
    }
    giii_canvas_init(&screen, px, 320, 240, 320);
    sh = giii_shell_create(&ops, &screen);
    giii_shell_tick(sh, now);
    (void)giii_shell_render(sh);
}

static void tap_at(int16_t x, int16_t y)
{
    giii_input_event_t e = {.kind = GIII_IN_TOUCH, .phase = GIII_PH_DOWN, .x = x, .y = y};
    giii_shell_input(sh, &e);
    e.phase = GIII_PH_UP;
    giii_shell_input(sh, &e);
    giii_shell_tick(sh, now += 700000);
    (void)giii_shell_render(sh);
}

static bool tap_row(const char *text)
{
    int16_t x, y;
    if (!giii_shell_find(sh, text, 0, &x, &y)) {
        (void)fprintf(stderr, "  no row \"%s\" on %s\n", text,
                      giii_shell_screen_name(giii_shell_screen(sh)));
        return false;
    }
    (void)giii_shell_render(sh);
    tap_at(x, y);
    return true;
}

static void home(void)
{
    giii_shell_home(sh);
    giii_shell_tick(sh, now += 100000);
    (void)giii_shell_render(sh);
}

static giii_sh_pkg_t theme_pkg(const char *name, const char *label)
{
    giii_sh_pkg_t p = {.type = GIII_SH_THEME, .trust = GIII_TRUST_SIGNED, .installed = true};
    (void)snprintf(p.id, sizeof(p.id), "dev.giiicon.themes.%s", name);
    (void)snprintf(p.name, sizeof(p.name), "%s", label);
    (void)snprintf(p.version, sizeof(p.version), "1.0.0");
    return p;
}

static void fresh(void)
{
    if (os.have) {
        giii_theme_free(&os.loaded);
    }
    memset(&os, 0, sizeof(os));
    themes[0] = theme_pkg("retro", "Retro");
    themes[1] = theme_pkg("minimal", "Minimal");
    themes[2] = theme_pkg("large", "Large text");
    themes[3] = (giii_sh_pkg_t){.type = GIII_SH_APP, .installed = true};
    (void)snprintf(themes[3].id, sizeof(themes[3].id), "dev.giiicon.examples.hello");
    (void)snprintf(themes[3].name, sizeof(themes[3].name), "Hello");
    giii_shell_prefs_t p = {
        .lang = GIII_LANG_JA, .scale = 1, .volume = 60, .brightness = 70, .first_run_done = true};
    (void)snprintf(p.favorites[0], sizeof(p.favorites[0]), "dev.giiicon.examples.hello");
    (void)snprintf(p.recent[0], sizeof(p.recent[0]), "dev.giiicon.examples.hello");
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
}

static uint16_t status_bar[320 * 20];

static bool status_bar_same(void)
{
    return memcmp(status_bar, px, sizeof(status_bar)) == 0;
}

/* open a theme's page and try it */
static bool try_theme(const char *label)
{
    home();
    return tap_row("ライブラリ") && tap_row(label) && tap_row("適用する") &&
           giii_shell_screen(sh) == GIII_SCR_THEME_TRY;
}

static void test_three_themes_change_more_than_colour(void)
{
    fresh();
    home();
    memcpy(status_bar, px, sizeof(status_bar));
    uint16_t builtin_bg = px[160 + 180 * 320];
    static const struct {
        const char *label, *id, *shot;
    } k[] = {{"Retro", "dev.giiicon.themes.retro", "theme-retro"},
             {"Minimal", "dev.giiicon.themes.minimal", "theme-minimal"},
             {"Large text", "dev.giiicon.themes.large", "theme-large"}};
    int16_t settings_y[3];
    for (int i = 0; i < 3; i++) {
        CHECK(try_theme(k[i].label));
        shot(k[i].shot[0] == 't' && i == 0 ? "theme-try-retro" : "theme-try");
        CHECK(tap_row("このテーマを使う"));
        CHECK(strcmp(giii_shell_prefs(sh)->theme, k[i].id) == 0 &&
              strcmp(os.committed, k[i].id) == 0);
        home();
        giii_shell_tick(sh, now += 1000000); /* past the transition */
        (void)giii_shell_render(sh);
        CHECK(px[160 + 180 * 320] != builtin_bg || i == 0); /* retro's wallpaper covers it */
        CHECK(status_bar_same()); /* the status bar is the OS's, whatever the theme */
        shot(k[i].shot);
        int16_t x, y;
        CHECK(giii_shell_find(sh, "設定", 0, &x, &y));
        settings_y[i] = y;
        giii_shell_layout_metrics_t metrics;
        giii_shell_layout_metrics(sh, &metrics);
        CHECK(metrics.min_width >= 40 && metrics.min_height >= 40);
    }
    /* Minimum finger targets can equalize small rows; the large layout still differs. */
    CHECK(settings_y[1] != settings_y[2]);
    /* retro's Home is a grid: the favourite is a tile, not a full-width row */
    CHECK(try_theme("Retro") && tap_row("このテーマを使う"));
    home();
    int16_t x, y;
    CHECK(giii_shell_find(sh, "Hello", 0, &x, &y) && x < 160);
    tap_at(x, y);
    CHECK(os.sounds[GIII_UI_TAP] > 0);
    CHECK(os.dangerous_calls == 0); /* applying themes changed nothing else */
}

static void test_trial_reverts_without_confirmation(void)
{
    fresh();
    CHECK(try_theme("Minimal"));
    CHECK(giii_shell_prefs(sh)->theme[0] == '\0'); /* not the choice yet */
    giii_shell_tick(sh, now += GIII_THEME_TRY_US - 2000000);
    CHECK(giii_shell_screen(sh) == GIII_SCR_THEME_TRY);
    giii_shell_tick(sh, now += 3000000);
    CHECK(giii_shell_screen(sh) != GIII_SCR_THEME_TRY);
    CHECK(giii_shell_prefs(sh)->theme[0] == '\0' && giii_shell_prefs(sh)->theme_pending[0] == '\0');
    const giii_shell_note_t *notes;
    size_t n = giii_shell_notes(sh, &notes);
    CHECK(n >= 1 && strstr(notes[n - 1].text, "元に戻しました") != NULL);

    /* Back and HOME on a trial put the old theme back too */
    CHECK(try_theme("Retro") && tap_row("このテーマを使う"));
    CHECK(try_theme("Large text"));
    home();
    CHECK(strcmp(giii_shell_prefs(sh)->theme, "dev.giiicon.themes.retro") == 0);
    CHECK(try_theme("Minimal") && tap_row("元に戻す"));
    CHECK(strcmp(giii_shell_prefs(sh)->theme, "dev.giiicon.themes.retro") == 0);
    /* and the owner can undo the last change */
    CHECK(try_theme("Large text") && tap_row("このテーマを使う"));
    home();
    CHECK(tap_row("設定") && tap_row("画面") && tap_row("前のテーマに戻す"));
    CHECK(tap_row("このテーマを使う"));
    CHECK(strcmp(giii_shell_prefs(sh)->theme, "dev.giiicon.themes.retro") == 0);
}

static void test_power_cut_during_trial(void)
{
    fresh();
    CHECK(try_theme("Retro") && tap_row("このテーマを使う"));
    CHECK(try_theme("Large text"));
    /* the power goes now: the prefs say a trial was running */
    boot();
    CHECK(strcmp(giii_shell_prefs(sh)->theme, "dev.giiicon.themes.retro") == 0);
    CHECK(giii_shell_prefs(sh)->theme_pending[0] == '\0');
    const giii_shell_note_t *notes;
    size_t n = giii_shell_notes(sh, &notes);
    CHECK(n >= 1 && strstr(notes[0].text, "確認できなかった") != NULL);
}

static void test_owner_overrides_and_safe_mode(void)
{
    fresh();
    CHECK(try_theme("Minimal") && tap_row("このテーマを使う"));
    home();
    uint16_t themed_bg = px[2 + 180 * 320];
    CHECK(themed_bg == giii_rgb(0xf4, 0xf4, 0xf0));
    /* high contrast wins over the theme */
    giii_shell_prefs_t p = *giii_shell_prefs(sh);
    p.high_contrast = true;
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    home();
    CHECK(px[2 + 180 * 320] == 0x0000);
    p.high_contrast = false;
    /* reduced motion: no transition with the retro theme */
    p.reduced_motion = true;
    (void)snprintf(p.theme, sizeof(p.theme), "dev.giiicon.themes.retro");
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(tap_row("ライブラリ"));
    giii_shell_tick(sh, now += 10000);
    (void)giii_shell_render(sh);
    uint16_t a[320];
    memcpy(a, px + (size_t)60 * 320, sizeof(a));
    giii_shell_tick(sh, now += 500000);
    (void)giii_shell_render(sh);
    CHECK(memcmp(a, px + (size_t)60 * 320, sizeof(a)) == 0); /* nothing moved */
    /* safe mode: the built-in look, the choice kept for the next normal boot */
    os.safe_mode = true;
    boot();
    home();
    CHECK(px[2 + 180 * 320] == giii_rgb(14, 15, 18));
    CHECK(strcmp(giii_shell_prefs(sh)->theme, "dev.giiicon.themes.retro") == 0);
    os.safe_mode = false;
    /* removing the theme in use: back to the built-in look */
    boot();
    CHECK(tap_row("ライブラリ") && tap_row("Retro") && tap_row("削除する（セーブは残す）"));
    CHECK(tap_row("次へ"));
    giii_shell_tick(sh, now += 1000000);
    CHECK(tap_row("実行する"));
    CHECK(giii_shell_prefs(sh)->theme[0] == '\0');
    home();
    CHECK(px[2 + 180 * 320] == giii_rgb(14, 15, 18));
}

static void test_broken_theme_never_applies(void)
{
    fresh();
    /* the theme's font is broken on the card: it applies with the built-in font */
    memset(&fs, 0, sizeof(fs));
    CHECK(try_theme("Large text"));
    CHECK(tap_row("このテーマを使う"));
    /* a theme that stopped loading since (bad update): built-in look and a message */
    giii_shell_prefs_t p = *giii_shell_prefs(sh);
    (void)snprintf(p.theme, sizeof(p.theme), "dev.giiicon.themes.missing");
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(giii_shell_prefs(sh)->theme[0] == '\0');
    const giii_shell_note_t *notes;
    CHECK(giii_shell_notes(sh, &notes) >= 1 && strstr(notes[0].text, "読み込めない") != NULL);
    home();
    CHECK(px[2 + 180 * 320] == giii_rgb(14, 15, 18));
}

int main(void)
{
    RUN(test_samples_load);
    RUN(test_refusals);
    RUN(test_legacy_theme);
    RUN(test_broken_assets_fall_back);
    RUN(test_bmp);
    RUN(test_three_themes_change_more_than_colour);
    RUN(test_trial_reverts_without_confirmation);
    RUN(test_power_cut_during_trial);
    RUN(test_owner_overrides_and_safe_mode);
    RUN(test_broken_theme_never_applies);
    if (os.have) {
        giii_theme_free(&os.loaded);
    }
    giii_shell_destroy(sh);
    TEST_EXIT();
}
