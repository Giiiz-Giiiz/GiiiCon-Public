/*
 * Theme check and preview for theme authors (#23): the same checks and the same shell the
 * device uses, on the PC. No firmware build is needed to make a theme.
 *
 *   giii_theme_check <theme dir> [--preview <out dir>]
 *
 * Prints refusals (exit 1) and warnings (assets that would fall back), and with --preview
 * writes home / library / settings / trial screenshots (BMP) of the theme.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "giii/shell/shell.h"
#include "giii/theme.h"

static const char *s_dir;
static giii_theme_loaded_t s_theme;
static bool s_loaded;

static uint8_t *slurp(const char *path, size_t max, size_t *len, bool *too_big)
{
    *too_big = false;
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return NULL;
    }
    (void)fseek(f, 0, SEEK_END);
    long n = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    if (n < 0 || (size_t)n > max) {
        (void)fclose(f);
        *too_big = true;
        return NULL;
    }
    uint8_t *b = malloc((size_t)n + 1);
    size_t got = b != NULL ? fread(b, 1, (size_t)n, f) : 0;
    (void)fclose(f);
    if (b != NULL) {
        b[got] = 0;
    }
    *len = got;
    return b;
}

static giii_err_t rd(void *ctx, const char *path, size_t max, uint8_t **data, size_t *len)
{
    (void)ctx;
    char p[1024];
    if (strncmp(path, "asset:", 6) == 0) {
        /* an asset package next to the theme: ../<id>/<path> */
        (void)snprintf(p, sizeof(p), "%s/../%s", s_dir, path + 6);
    } else {
        (void)snprintf(p, sizeof(p), "%s/%s", s_dir, path);
    }
    bool big;
    *data = slurp(p, max, len, &big);
    return *data != NULL ? GIII_OK : big ? GIII_ERR_NO_SPACE : GIII_ERR_NOT_FOUND;
}

/* --- preview: the real shell over a tiny fake device ------------------------------------------ */

static int style_fn(void *c, const char *id, giii_shell_style_t *out, char *why, size_t n)
{
    (void)c;
    (void)why;
    (void)n;
    giii_shell_default_style(out);
    if (id[0] && s_loaded) {
        giii_theme_style(&s_theme, out);
    }
    return 0;
}

static bool inst_fn(void *c, uint32_t i, giii_sh_pkg_t *o)
{
    (void)c;
    static const char *const names[] = {"Puzzle", "Pet", "Music", "This theme"};
    if (i >= 4) {
        return false;
    }
    memset(o, 0, sizeof(*o));
    (void)snprintf(o->id, sizeof(o->id), "dev.example.preview%u", (unsigned)i);
    (void)snprintf(o->name, sizeof(o->name), "%s", names[i]);
    (void)snprintf(o->version, sizeof(o->version), "1.0.0");
    o->type = i == 3 ? GIII_SH_THEME : GIII_SH_APP;
    o->installed = true;
    return true;
}

static giii_shell_prefs_t s_prefs;

static bool load_fn(void *c, const char *key, void *buf, size_t len)
{
    (void)c;
    (void)key;
    if (len != sizeof(s_prefs)) {
        return false;
    }
    memcpy(buf, &s_prefs, len);
    return true;
}

static void write_bmp(const char *path, const uint16_t *px)
{
    static uint8_t bmp[54 + 320 * 240 * 3];
    uint32_t total = sizeof(bmp), off = 54, hs = 40;
    int32_t w = 320, h = 240;
    memset(bmp, 0, 54);
    bmp[0] = 'B';
    bmp[1] = 'M';
    memcpy(bmp + 2, &total, 4);
    memcpy(bmp + 10, &off, 4);
    memcpy(bmp + 14, &hs, 4);
    memcpy(bmp + 18, &w, 4);
    memcpy(bmp + 22, &h, 4);
    bmp[26] = 1;
    bmp[28] = 24;
    for (int y = 0; y < 240; y++) {
        uint8_t *row = bmp + 54 + (size_t)(239 - y) * 960u;
        for (int x = 0; x < 320; x++) {
            uint16_t c = px[y * 320 + x];
            row[3 * x + 2] = (uint8_t)(((c >> 11) & 31) * 255 / 31);
            row[3 * x + 1] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            row[3 * x + 0] = (uint8_t)((c & 31) * 255 / 31);
        }
    }
    FILE *f = fopen(path, "wb");
    if (f != NULL) {
        size_t n = fwrite(bmp, 1, sizeof(bmp), f);
        (void)n;
        (void)fclose(f);
    }
}

static int preview(const char *out)
{
    static uint16_t px[320 * 240];
    giii_canvas_t screen;
    giii_canvas_init(&screen, px, 320, 240, 320);
    s_prefs = (giii_shell_prefs_t){
        .lang = GIII_LANG_JA, .scale = 1, .volume = 60, .brightness = 70, .first_run_done = true};
    (void)snprintf(s_prefs.theme, sizeof(s_prefs.theme), "dev.example.preview3");
    for (int i = 0; i < 3; i++) {
        (void)snprintf(s_prefs.favorites[i], sizeof(s_prefs.favorites[i]), "dev.example.preview%d",
                       i);
    }
    (void)snprintf(s_prefs.recent[0], sizeof(s_prefs.recent[0]), "dev.example.preview0");
    giii_shell_ops_t ops = {.installed = inst_fn, .theme_style = style_fn, .load = load_fn};
    giii_shell_t *sh = giii_shell_create(&ops, &screen);
    if (sh == NULL) {
        return 1;
    }
    (void)mkdir(out, 0755);
    static const struct {
        const char *name, *row;
        bool from_home;
    } k[] = {{"home", NULL, true},
             {"library", "ライブラリ", true},
             {"settings", "設定", true},
             {"display", "画面", false}};
    char path[1024];
    int64_t now = 1000000;
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        if (k[i].from_home) {
            giii_shell_home(sh);
        }
        if (k[i].row != NULL) {
            int16_t x, y;
            if (giii_shell_find(sh, k[i].row, 0, &x, &y)) {
                giii_input_event_t e = {
                    .kind = GIII_IN_TOUCH, .phase = GIII_PH_DOWN, .x = x, .y = y};
                giii_shell_input(sh, &e);
                e.phase = GIII_PH_UP;
                giii_shell_input(sh, &e);
            }
        }
        giii_shell_tick(sh, now += 2000000); /* past any transition */
        (void)giii_shell_render(sh);
        (void)snprintf(path, sizeof(path), "%s/%s.bmp", out, k[i].name);
        write_bmp(path, px);
        (void)printf("preview: %s\n", path);
    }
    giii_shell_destroy(sh);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2 && !(argc == 4 && strcmp(argv[2], "--preview") == 0)) {
        (void)fprintf(stderr, "usage: %s <theme dir> [--preview <out dir>]\n", argv[0]);
        return 2;
    }
    s_dir = argv[1];
    char p[1024];
    (void)snprintf(p, sizeof(p), "%s/theme.json", s_dir);
    size_t len = 0;
    bool big;
    char *json = (char *)slurp(p, GIII_THEME_JSON_MAX, &len, &big);
    if (json == NULL) {
        (void)fprintf(stderr, "error: %s %s\n", p, big ? "is over 8 KB" : "is missing");
        return 1;
    }
    giii_theme_files_t files = {rd, NULL, NULL};
    char why[200] = "";
    giii_err_t e = giii_theme_load(&s_theme, json, len, &files, why, sizeof(why));
    free(json);
    if (e != GIII_OK) {
        (void)fprintf(stderr, "error: %s\n", why);
        return 1;
    }
    s_loaded = true;
    for (uint8_t i = 0; i < s_theme.warn.n; i++) {
        (void)printf("warning: %s\n", s_theme.warn.msg[i]);
    }
    (void)printf("ok: schema %u, %u bytes of assets (budget %u), font %s, home %s\n",
                 (unsigned)s_theme.t.schema, (unsigned)s_theme.bytes, (unsigned)GIII_THEME_BUDGET,
                 s_theme.has_font ? "theme" : "built-in",
                 s_theme.t.home == GIII_HOME_GRID    ? "grid"
                 : s_theme.t.home == GIII_HOME_LARGE ? "large"
                                                     : "list");
    int rc = argc == 4 ? preview(argv[3]) : 0;
    giii_theme_free(&s_theme);
    return rc;
}
