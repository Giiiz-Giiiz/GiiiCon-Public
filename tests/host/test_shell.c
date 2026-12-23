#include <sys/stat.h>

#include "giii/camera/camera.h"
#include "giii/core/supervisor.h"
#include "giii/shell/shell.h"
#include "giii_test.h"

/* --- a small fake world -------------------------------------------------------------------- */

static struct {
    giii_sh_status_t st;
    giii_sh_pkg_t inst[8];
    int ninst;
    giii_sh_pkg_t cat[6];
    int ncat;
    bool theme_ok;
    char applied_theme[65];
    char launched[65];
    int launches;
    char removed[65];
    bool removed_keep;
    int deleted_saves;
    int resets;
    giii_sh_app_perms_t perms[3];
    int nperms;
    uint32_t revoked;
    int exports;
    uint8_t brightness, volume;
    bool airplane_set;
    uint8_t prefs_blob[2048];
    size_t prefs_len;
    int native_consents, native_enables;
    int joins, file_picks, file_cancels, nfiles, hardware_checks;
    int sd_starts, sd_stops, sd_formats, sd_error;
    bool text_active, text_secret;
    bool launcher_trial;
    giii_shell_wifi_ap_t aps[4];
    uint16_t naps;
    int scans, scan_result, scan_error, join_error;
    char joined_ssid[33], joined_pass[65], picked_path[192];
    char consented[65];
    int replaces;
    bool icons; /* the puzzle app has its own Home tile image */
} w;

static void st_fn(void *c, giii_sh_status_t *o)
{
    (void)c;
    *o = w.st;
}

static bool inst_fn(void *c, uint32_t i, giii_sh_pkg_t *o)
{
    (void)c;
    if ((int)i >= w.ninst) {
        return false;
    }
    *o = w.inst[i];
    return true;
}

#define ICON_GREEN 0x07E0 /* a colour the shell itself never draws */
static uint16_t icon_px[48 * 48];

static bool icon_fn(void *c, const char *id, giii_shell_image_t *out)
{
    (void)c;
    if (!w.icons || strcmp(id, "dev.giiicon.samples.puzzle") != 0) {
        return false;
    }
    *out = (giii_shell_image_t){icon_px, 48, 48};
    return true;
}

static bool about_fn(void *c, const char *id, uint8_t lang, char *out, size_t cap)
{
    (void)c;
    if (!w.icons || strcmp(id, "dev.giiicon.samples.puzzle") != 0) {
        return false;
    }
    (void)snprintf(out, cap, "%s",
                   lang == GIII_LANG_JA ? "絵をそろえるパズル" : "A picture puzzle");
    return true;
}

static int cat_fn(void *c, uint32_t i, giii_sh_pkg_t *o)
{
    (void)c;
    if (w.st.wifi != 2) {
        return GIII_ERR_UNAVAILABLE;
    }
    if ((int)i >= w.ncat) {
        return GIII_ERR_NOT_FOUND;
    }
    *o = w.cat[i];
    for (int k = 0; k < w.ninst; k++) {
        if (strcmp(w.inst[k].id, o->id) == 0) {
            o->installed = true;
        }
    }
    return 0;
}

static int get_fn(void *c, const char *id)
{
    (void)c;
    for (int i = 0; i < w.ncat; i++) {
        if (strcmp(w.cat[i].id, id) == 0) {
            w.inst[w.ninst] = w.cat[i];
            w.inst[w.ninst].installed = true;
            w.ninst++;
            return 0;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

static int replace_fn(void *c, const char *id)
{
    (void)c;
    (void)id;
    w.replaces++;
    return 0;
}

static int launch_fn(void *c, const char *id)
{
    (void)c;
    (void)snprintf(w.launched, sizeof(w.launched), "%s", id);
    w.launches++;
    return 0;
}

static int uninst_fn(void *c, const char *id, bool keep)
{
    (void)c;
    (void)snprintf(w.removed, sizeof(w.removed), "%s", id);
    w.removed_keep = keep;
    for (int i = 0; i < w.ninst; i++) {
        if (strcmp(w.inst[i].id, id) == 0) {
            w.inst[i] = w.inst[--w.ninst];
        }
    }
    return 0;
}

static int theme_fn(void *c, const char *id)
{
    (void)c;
    (void)snprintf(w.applied_theme, sizeof(w.applied_theme), "%s", id);
    return 0;
}

static int style_fn(void *c, const char *id, giii_shell_style_t *out, char *why, size_t n)
{
    (void)c;
    giii_shell_default_style(out);
    if (id[0] == '\0') {
        return 0;
    }
    if (!w.theme_ok) {
        (void)snprintf(why, n, "theme.json is not valid JSON");
        return GIII_ERR_CORRUPT; /* an unreadable theme */
    }
    out->accent = out->button = out->focus = giii_rgb(255, 136, 0);
    out->button_fg = 0x0000;
    out->bg = giii_rgb(40, 20, 0);
    return 0;
}

static int saves_fn(void *c, const char *id)
{
    (void)c;
    (void)id;
    w.deleted_saves++;
    return 0;
}

static bool perms_fn(void *c, uint32_t i, giii_sh_app_perms_t *o)
{
    (void)c;
    if ((int)i >= w.nperms) {
        return false;
    }
    *o = w.perms[i];
    return true;
}

static int revoke_fn(void *c, const char *app, uint32_t perms)
{
    (void)c;
    (void)app;
    w.revoked |= perms;
    return 0;
}

static size_t diag_fn(void *c, char *out, size_t cap)
{
    (void)c;
    return (size_t)snprintf(out, cap, "build test, 0 crashes");
}

static int export_fn(void *c)
{
    (void)c;
    w.exports++;
    return 0;
}

static int reset_fn(void *c, bool keep)
{
    (void)c;
    (void)keep;
    w.resets++;
    return 0;
}

static void bright_fn(void *c, uint8_t v)
{
    (void)c;
    w.brightness = v;
}

static void vol_fn(void *c, uint8_t v)
{
    (void)c;
    w.volume = v;
}

static void air_fn(void *c, bool on)
{
    (void)c;
    w.st.airplane = on;
    w.airplane_set = true;
}

static bool load_fn(void *c, const char *k, void *buf, size_t len)
{
    (void)c;
    (void)k;
    if (w.prefs_len != len) {
        return false;
    }
    memcpy(buf, w.prefs_blob, len);
    return true;
}

static void save_fn(void *c, const char *k, const void *buf, size_t len)
{
    (void)c;
    (void)k;
    if (len <= sizeof(w.prefs_blob)) {
        memcpy(w.prefs_blob, buf, len);
        w.prefs_len = len;
    }
}

static int consent_fn(void *c, const char *id)
{
    (void)c;
    w.native_consents++;
    (void)snprintf(w.consented, sizeof(w.consented), "%s", id);
    return 0;
}

static int native_enable_fn(void *c, const char *id)
{
    (void)c;
    w.native_enables++;
    for (int i = 0; i < w.ninst; i++)
        if (strcmp(w.inst[i].id, id) == 0)
            w.inst[i].crashed = false;
    return 0;
}

static int wifi_join_fn(void *ctx, const char *ssid, const char *pass)
{
    (void)ctx;
    w.joins++;
    (void)snprintf(w.joined_ssid, sizeof(w.joined_ssid), "%s", ssid);
    (void)snprintf(w.joined_pass, sizeof(w.joined_pass), "%s", pass);
    return w.join_error;
}
static void text_session_fn(void *ctx, bool active, bool secret)
{
    (void)ctx;
    w.text_active = active;
    w.text_secret = secret;
}

static int wifi_scan_fn(void *ctx)
{
    (void)ctx;
    w.scans++;
    return w.scan_error;
}

static int wifi_scan_item_fn(void *ctx, uint16_t i, giii_shell_wifi_ap_t *out)
{
    (void)ctx;
    if (w.scan_result != GIII_OK)
        return w.scan_result;
    if (i >= w.naps)
        return GIII_ERR_NOT_FOUND;
    *out = w.aps[i];
    return GIII_OK;
}
static int file_item_fn(void *ctx, uint32_t i, giii_sh_file_t *out)
{
    (void)ctx;
    if (!w.st.sd_present)
        return GIII_ERR_UNAVAILABLE;
    if (i >= (uint32_t)w.nfiles)
        return GIII_ERR_NOT_FOUND;
    if (i == 0) {
        (void)snprintf(out->path, sizeof(out->path), "photo.bmp");
        (void)snprintf(out->name, sizeof(out->name), "Photo");
    } else {
        (void)snprintf(out->path, sizeof(out->path), "file%u.bmp", i);
        (void)snprintf(out->name, sizeof(out->name), "File%u", i);
    }
    return GIII_OK;
}
static int file_chosen_fn(void *ctx, const char *path)
{
    (void)ctx;
    if (path == NULL) {
        w.file_cancels++;
        return GIII_OK;
    }
    w.file_picks++;
    (void)snprintf(w.picked_path, sizeof(w.picked_path), "%s", path);
    return GIII_OK;
}
static bool hardware_item_fn(void *ctx, uint32_t i, char name[48], char state[64])
{
    (void)ctx;
    if (i > 0)
        return false;
    (void)snprintf(name, 48, "touch");
    (void)snprintf(state, 64, "unavailable (not hardware verified)");
    return true;
}

static int hardware_check_fn(void *ctx, uint32_t i)
{
    (void)ctx;
    CHECK(i == 0);
    w.hardware_checks++;
    return GIII_ERR_UNAVAILABLE;
}

static int sd_drive_fn(void *ctx, bool on)
{
    (void)ctx;
    if (on)
        w.sd_starts++;
    else
        w.sd_stops++;
    if (w.sd_error != GIII_OK)
        return w.sd_error;
    w.st.sd_exported = on;
    w.st.usb_exposed = on;
    return GIII_OK;
}

static int sd_format_fn(void *ctx)
{
    (void)ctx;
    w.sd_formats++;
    if (w.sd_error != GIII_OK)
        return w.sd_error;
    w.st.sd_present = true; /* an unreadable card mounts afterwards */
    return GIII_OK;
}

static bool sd_exported_fn(void *ctx)
{
    (void)ctx;
    return w.st.sd_exported;
}

static int profile_plan_fn(void *ctx, const char *id, giii_sh_plan_row_t *rows, uint8_t max,
                           uint8_t *n, bool *trial)
{
    (void)ctx;
    (void)id;
    CHECK(max > 0);
    memset(rows, 0, sizeof(*rows));
    (void)snprintf(rows->label, sizeof(rows->label), "Brightness / 明るさ");
    (void)snprintf(rows->from, sizeof(rows->from), "70%%");
    (void)snprintf(rows->to, sizeof(rows->to), "50%%");
    rows->status = GIII_SH_PLAN_CHANGE;
    *n = 1;
    *trial = true;
    return GIII_OK;
}

static int profile_enable_fn(void *ctx, const char *id, bool *trial)
{
    (void)ctx;
    (void)id;
    *trial = true;
    return GIII_OK;
}

static bool ext_item_fn(void *ctx, uint32_t index, giii_sh_ext_t *out)
{
    (void)ctx;
    if (index != 0)
        return false;
    memset(out, 0, sizeof(*out));
    (void)snprintf(out->name, sizeof(out->name), "Alternative Home");
    (void)snprintf(out->point, sizeof(out->point), "launcher.provider");
    out->launcher = out->enabled = true;
    return true;
}

static int launcher_try_fn(void *ctx, uint32_t index)
{
    (void)ctx;
    CHECK(index == 0);
    w.launcher_trial = true;
    return GIII_OK;
}

static bool launcher_trial_fn(void *ctx)
{
    (void)ctx;
    return w.launcher_trial;
}

static int launcher_end_fn(void *ctx, bool keep)
{
    (void)ctx;
    (void)keep;
    w.launcher_trial = false;
    return GIII_OK;
}

static const giii_shell_ops_t ops = {.status = st_fn,
                                     .profile_plan = profile_plan_fn,
                                     .profile_enable = profile_enable_fn,
                                     .ext_item = ext_item_fn,
                                     .launcher_try = launcher_try_fn,
                                     .launcher_trial = launcher_trial_fn,
                                     .launcher_end = launcher_end_fn,
                                     .sd_drive = sd_drive_fn,
                                     .sd_format = sd_format_fn,
                                     .sd_exported = sd_exported_fn,
                                     .wifi_join = wifi_join_fn,
                                     .wifi_scan = wifi_scan_fn,
                                     .wifi_scan_item = wifi_scan_item_fn,
                                     .text_session = text_session_fn,
                                     .file_item = file_item_fn,
                                     .file_chosen = file_chosen_fn,
                                     .hardware_item = hardware_item_fn,
                                     .hardware_check = hardware_check_fn,
                                     .native_consent = consent_fn,
                                     .native_enable = native_enable_fn,
                                     .installed = inst_fn,
                                     .pkg_icon = icon_fn,
                                     .pkg_about = about_fn,
                                     .catalog = cat_fn,
                                     .get = get_fn,
                                     .get_replace = replace_fn,
                                     .launch = launch_fn,
                                     .uninstall = uninst_fn,
                                     .apply_theme = theme_fn,
                                     .delete_saves = saves_fn,
                                     .app_perms = perms_fn,
                                     .revoke = revoke_fn,
                                     .diagnostics = diag_fn,
                                     .export_diagnostics = export_fn,
                                     .factory_reset = reset_fn,
                                     .set_brightness = bright_fn,
                                     .set_volume = vol_fn,
                                     .set_airplane = air_fn,
                                     .load = load_fn,
                                     .save = save_fn,
                                     .theme_style = style_fn};

static giii_sh_pkg_t pkg(const char *id, const char *name, uint8_t type, uint8_t trust)
{
    giii_sh_pkg_t p = {.type = type, .trust = trust, .size = 40000};
    (void)snprintf(p.id, sizeof(p.id), "%s", id);
    (void)snprintf(p.name, sizeof(p.name), "%s", name);
    (void)snprintf(p.version, sizeof(p.version), "1.0.0");
    return p;
}

static void world(void)
{
    memset(&w, 0, sizeof(w));
    w.st = (giii_sh_status_t){.battery = 80,
                              .wifi = 0,
                              .sd_present = false,
                              .wall_s = 0,
                              .free_bytes = 2000000,
                              .total_bytes = 3000000};
    w.cat[0] = pkg("dev.giiicon.samples.puzzle", "Puzzle", GIII_SH_APP, GIII_TRUST_OFFICIAL);
    w.cat[0].permissions = GIII_PERM_NETWORK;
    w.cat[0].reviewed = true;
    w.cat[1] = pkg("dev.giiicon.samples.retro", "Retro", GIII_SH_THEME, GIII_TRUST_OFFICIAL);
    w.cat[2] = pkg("dev.giiicon.samples.night", "Night", GIII_SH_PROFILE, GIII_TRUST_OFFICIAL);
    w.ncat = 3;
    w.theme_ok = true;
    w.nfiles = 1;
}

/* --- driving it like a person ----------------------------------------------------------------- */

static uint16_t px[320 * 240];
static uint16_t capture_px[320 * 240];
static giii_canvas_t screen;
static giii_shell_t *sh;
static int64_t now = 1000000;
static int taps;
static int shots;
static bool screens_seen[GIII_SCR_COUNT];

static void check_layout(void)
{
    giii_shell_layout_metrics_t m;
    giii_shell_layout_metrics(sh, &m);
    /* The keyboard is the one exception: the whole QWERTY needs ten 32 px keys per row. */
    bool kb = giii_shell_screen(sh) == GIII_SCR_KEYBOARD;
    int16_t need_w = kb ? 32 : 40, need_h = kb ? 36 : 40;
    if (m.text_violations != 0 || m.min_height < need_h || m.min_width < need_w) {
        (void)fprintf(stderr, "layout %s lang=%u scale=%u: text=%u targets=%u min=%dx%d\n",
                      giii_shell_screen_name(giii_shell_screen(sh)), giii_shell_prefs(sh)->lang,
                      giii_shell_prefs(sh)->scale, m.text_violations, m.targets, m.min_width,
                      m.min_height);
    }
    CHECK(m.text_violations == 0);
    CHECK(m.targets > 0 && m.min_height >= need_h && m.min_width >= need_w);
    CHECK(m.font_height >= 12 && m.font_height <= 18);
}

static void shot_with_focus(const char *name, const char *focus)
{
    screens_seen[giii_shell_screen(sh)] = true;
    int16_t focus_x, focus_y;
    if (focus != NULL) {
        CHECK(giii_shell_find(sh, focus, 0, &focus_x, &focus_y));
        CHECK(focus_y >= 20 && focus_y < 240); /* inside the content area */
    }
    giii_shell_render(sh);
    static uint8_t bmp[320 * 240 * 3 + 64];
    giii_canvas_t capture;
    CHECK(giii_canvas_init(&capture, capture_px, 320, 240, 320) == GIII_OK);
    CHECK(giii_shell_capture(sh, &capture));
    giii_image_t img = {(uint8_t *)capture_px, 320, 240, 640, GIII_PIX_RGB565};
    size_t n = giii_img_bmp(&img, bmp, sizeof(bmp));
    (void)mkdir(GIII_SHOTS, 0755);
    char path[256];
    (void)snprintf(path, sizeof(path), "%s/%02d-%s.bmp", GIII_SHOTS, ++shots, name);
    FILE *f = fopen(path, "wb");
    if (f != NULL) {
        (void)fwrite(bmp, 1, n, f);
        CHECK(fclose(f) == 0);
    }
    /* The same actual screen state in both languages and both owner font sizes. */
    giii_shell_prefs_t saved = *giii_shell_prefs(sh);
    for (uint8_t lang = 0; lang < 2; lang++) {
        for (uint8_t scale = 1; scale <= 2; scale++) {
            giii_shell_prefs_t variant = saved;
            variant.lang = lang;
            variant.scale = scale;
            giii_shell_set_prefs(sh, &variant);
            if (focus != NULL) {
                CHECK(giii_shell_find(sh, focus, 0, &focus_x, &focus_y));
                CHECK(focus_y >= 20 && focus_y < 240); /* inside the content area */
            }
            giii_shell_render(sh);
            check_layout();
            CHECK(giii_shell_capture(sh, &capture));
            n = giii_img_bmp(&img, bmp, sizeof(bmp));
            (void)snprintf(path, sizeof(path), "%s/%02d-%s-%s-%s.bmp", GIII_SHOTS, shots, name,
                           lang == 0 ? "ja" : "en", scale == 1 ? "normal" : "large");
            f = fopen(path, "wb");
            CHECK(f != NULL);
            if (f != NULL) {
                CHECK(fwrite(bmp, 1, n, f) == n);
                CHECK(fclose(f) == 0);
            }
            const giii_shell_row_t *rows;
            size_t count = giii_shell_rows(sh, &rows);
            static char labels[GIII_SHELL_MAX_ROWS][256];
            for (size_t i = 0; i < count; i++)
                (void)snprintf(labels[i], sizeof(labels[i]), "%s", rows[i].title);
            for (size_t i = 0; i < count; i++) {
                int16_t x, y;
                if (giii_shell_find(sh, labels[i], 0, &x, &y)) {
                    giii_shell_render(sh);
                    check_layout();
                }
            }
        }
    }
    giii_shell_set_prefs(sh, &saved);
    giii_shell_render(sh);
}

static void shot(const char *name)
{
    shot_with_focus(name, NULL);
}

static void touch(int16_t x, int16_t y)
{
    giii_input_event_t e = {.kind = GIII_IN_POINTER, .phase = GIII_PH_DOWN, .x = x, .y = y};
    giii_shell_input(sh, &e);
    e.phase = GIII_PH_UP;
    giii_shell_input(sh, &e);
    now += 300000;
    giii_shell_tick(sh, now);
    giii_shell_render(sh);
    taps++;
}

static bool tap_row(const char *text)
{
    int16_t x, y;
    if (giii_shell_screen(sh) == GIII_SCR_CONFIRM) {
        giii_shell_tick(sh, now += 700000); /* a person reads the question first */
    }
    giii_shell_render(sh);
    if (!giii_shell_find(sh, text, 0, &x, &y)) {
        (void)fprintf(stderr, "  no row \"%s\" on %s\n", text,
                      giii_shell_screen_name(giii_shell_screen(sh)));
        return false;
    }
    touch(x, y);
    return true;
}

static void tap_part(const char *text, int part)
{
    int16_t x, y;
    CHECK(giii_shell_find(sh, text, part, &x, &y));
    touch(x, y);
}

static void nav(int which)
{
    int16_t x, y;
    giii_shell_nav_point(sh, which, &x, &y);
    touch(x, y);
}

static void button(uint16_t code)
{
    giii_input_event_t e = {.kind = GIII_IN_BUTTON, .code = code, .value = 1};
    giii_shell_input(sh, &e);
    now += 200000;
    giii_shell_tick(sh, now);
    giii_shell_render(sh);
}

static uint8_t scr(void)
{
    return giii_shell_screen(sh);
}

static bool has_row(const char *text)
{
    const giii_shell_row_t *rows;
    size_t n = giii_shell_rows(sh, &rows);
    for (size_t i = 0; i < n; i++) {
        if (strstr(rows[i].title, text) != NULL || strstr(rows[i].sub, text) != NULL ||
            strstr(rows[i].value, text) != NULL) {
            return true;
        }
    }
    return false;
}

static void boot(void)
{
    giii_shell_destroy(sh);
    giii_canvas_init(&screen, px, 320, 240, 320);
    sh = giii_shell_create(&ops, &screen);
    giii_shell_tick(sh, now);
    giii_shell_render(sh);
}

/* The acceptance path of #22, touch only, counting taps per task. */
static void test_first_user_task_path(void)
{
    world();
    boot();
    CHECK(scr() == GIII_SCR_FIRST_RUN);
    shot("first-run-language");
    int t0 = taps;
    CHECK(tap_row("日本語"));
    shot("first-run-clock");
    for (int i = 0; i < 4; i++) {
        CHECK(tap_row(i == 2 ? "あとで" : "次へ"));
        if (i == 3) {
            shot("first-run-sd");
        }
    }
    CHECK(tap_row("はじめる"));
    CHECK(scr() == GIII_SCR_HOME && giii_shell_prefs(sh)->first_run_done);
    int setup_taps = taps - t0;
    shot("home-empty");

    /* offline first: the catalog explains itself and points to Wi-Fi */
    CHECK(tap_row("ストア"));
    CHECK(has_row("オフラインです"));
    shot("catalog-offline");
    w.st.wifi = 2; /* connected */
    giii_shell_tick(sh, now += 100000);
    CHECK(has_row("Puzzle") && has_row("Retro"));
    shot("catalog");

    /* get an app, then open it (separate steps) */
    t0 = taps;
    CHECK(tap_row("Puzzle"));
    CHECK(scr() == GIII_SCR_DETAIL && has_row("公式") && has_row("ネットワーク"));
    shot("detail-catalog");
    CHECK(tap_row("入手する"));
    CHECK(w.ninst == 1 && has_row("起動する"));
    CHECK(tap_row("起動する"));
    CHECK(w.launches == 1 && strcmp(w.launched, "dev.giiicon.samples.puzzle") == 0);
    int install_taps = taps - t0;

    /* change the theme and go back to the default */
    t0 = taps;
    nav(0);
    CHECK(scr() == GIII_SCR_CATALOG);
    CHECK(tap_row("Retro"));
    CHECK(tap_row("入手する"));
    CHECK(tap_row("適用する"));
    CHECK(scr() == GIII_SCR_THEME_TRY && giii_shell_prefs(sh)->theme[0] == '\0');
    shot("theme-trial");
    CHECK(tap_row("このテーマを使う"));
    CHECK(strcmp(giii_shell_prefs(sh)->theme, "dev.giiicon.samples.retro") == 0);
    CHECK(strcmp(w.applied_theme, "dev.giiicon.samples.retro") == 0);
    CHECK(px[2 + 120 * 320] == giii_rgb(40, 20, 0)); /* the content area uses the theme */
    shot("detail-theme-applied");
    CHECK(tap_row("元のテーマに戻す"));
    CHECK(giii_shell_prefs(sh)->theme[0] == '\0' && w.applied_theme[0] == '\0');
    int theme_taps = taps - t0;

    /* something arrives over USB (#20): it shows up with its origin */
    w.inst[w.ninst++] = pkg("dev.example.hello", "Hello USB", GIII_SH_APP, GIII_TRUST_SIGNED);
    nav(1);
    CHECK(scr() == GIII_SCR_HOME && has_row("Puzzle")); /* recent */
    shot("home-recent");
    CHECK(tap_row("ライブラリ"));
    CHECK(has_row("Hello USB"));
    shot("library");
    CHECK(tap_row("Hello USB"));
    CHECK(has_row("署名済み"));
    nav(0);

    /* remove the app but keep its saves: two steps, two positions, not too fast */
    t0 = taps;
    CHECK(tap_row("Puzzle"));
    CHECK(tap_row("削除する（セーブは残す）"));
    CHECK(scr() == GIII_SCR_CONFIRM);
    shot("confirm-1");
    int16_t nx, ny, dx, dy;
    CHECK(giii_shell_find(sh, "次へ", 0, &nx, &ny));
    CHECK(tap_row("次へ"));
    shot("confirm-2");
    CHECK(giii_shell_find(sh, "実行する", 0, &dx, &dy));
    CHECK(dy != ny); /* step 2's button is not where step 1's was */
    CHECK(tap_row("実行する"));
    CHECK(strcmp(w.removed, "dev.giiicon.samples.puzzle") == 0 && w.removed_keep);
    CHECK(scr() == GIII_SCR_LIBRARY);
    int remove_taps = taps - t0;
    (void)fprintf(stderr,
                  "  taps: setup %d, find+get+open %d, theme+revert %d, remove keeping saves %d\n",
                  setup_taps, install_taps, theme_taps, remove_taps);
    CHECK(setup_taps <= 6 && install_taps <= 4 && theme_taps <= 6 && remove_taps <= 5);
}

static void test_offline_without_sd_reaches_recovery_by_touch(void)
{
    world();
    boot();
    CHECK(tap_row("English"));
    for (int i = 0; i < 4; i++) {
        CHECK(tap_row(i == 2 ? "Later" : "Next"));
    }
    CHECK(tap_row("Start"));
    CHECK(tap_row("Settings"));
    shot("settings-en");
    CHECK(tap_row("Recovery"));
    CHECK(scr() == GIII_SCR_RECOVERY && has_row("factory reset"));
    shot("recovery-en");
    CHECK(tap_row("Diagnostics"));
    CHECK(has_row("0 crashes"));
    CHECK(tap_row("Export"));
    CHECK(w.exports == 1);
    nav(1);
    CHECK(tap_row("Settings"));
    CHECK(tap_row("Storage"));
    CHECK(has_row("internal storage"));
}

static void test_broken_theme_keeps_system_paths(void)
{
    world();
    boot();
    giii_shell_prefs_t p = *giii_shell_prefs(sh);
    p.first_run_done = true;
    (void)snprintf(p.theme, sizeof(p.theme), "dev.bad.theme");
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    w.theme_ok = false; /* the theme does not load */
    w.inst[w.ninst++] =
        pkg("dev.giiicon.samples.puzzle", "Puzzle", GIII_SH_APP, GIII_TRUST_OFFICIAL);
    boot();
    CHECK(scr() == GIII_SCR_HOME);
    CHECK(px[2 + 120 * 320] == giii_rgb(14, 15, 18)); /* falls back to the built-in palette */
    CHECK(giii_shell_prefs(sh)->theme[0] == '\0');    /* and says so */
    const giii_shell_note_t *notes;
    CHECK(giii_shell_notes(sh, &notes) >= 1);
    CHECK(tap_row("ライブラリ") && tap_row("Puzzle") && tap_row("セーブも含めて削除"));
    CHECK(scr() == GIII_SCR_CONFIRM);
    nav(1); /* HOME always works, even from a dialog */
    CHECK(scr() == GIII_SCR_HOME && w.removed[0] == '\0');
}

static void test_destructive_needs_two_slow_steps(void)
{
    world();
    w.inst[w.ninst++] =
        pkg("dev.giiicon.samples.puzzle", "Puzzle", GIII_SH_APP, GIII_TRUST_OFFICIAL);
    boot();
    giii_shell_prefs_t p = *giii_shell_prefs(sh);
    p.first_run_done = true;
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(tap_row("ライブラリ") && tap_row("Puzzle") && tap_row("セーブだけ削除"));
    /* two very fast taps on the same spot: nothing happens */
    int16_t x, y;
    CHECK(giii_shell_find(sh, "次へ", 0, &x, &y));
    giii_input_event_t e = {.kind = GIII_IN_POINTER, .phase = GIII_PH_DOWN, .x = x, .y = y};
    giii_shell_tick(sh, now += 100000);
    giii_shell_input(sh, &e);
    e.phase = GIII_PH_UP;
    giii_shell_input(sh, &e);
    CHECK(scr() == GIII_SCR_CONFIRM && w.deleted_saves == 0);
    CHECK(tap_row("次へ"));
    CHECK(tap_row("実行する"));
    CHECK(w.deleted_saves == 1);
    CHECK(scr() == GIII_SCR_DETAIL);
}

static void test_controller_only_and_accessibility(void)
{
    world();
    boot();
    button(GIII_BTN_A); /* 日本語 (first row) */
    for (int i = 0; i < 5; i++) {
        button(GIII_BTN_A); /* next, next, later, next, start */
    }
    CHECK(scr() == GIII_SCR_HOME);
    /* Home -> Settings -> Accessibility -> high contrast, buttons only */
    for (int i = 0; i < 6 && !(scr() == GIII_SCR_SETTINGS); i++) {
        const giii_shell_row_t *rows;
        size_t n = giii_shell_rows(sh, &rows);
        (void)n;
        button(GIII_BTN_DOWN);
        button(GIII_BTN_A);
        if (scr() != GIII_SCR_SETTINGS) {
            button(GIII_BTN_B);
        }
    }
    CHECK(scr() == GIII_SCR_SETTINGS);
    for (int i = 0; i < 5; i++) {
        button(GIII_BTN_DOWN);
    }
    button(GIII_BTN_A);
    CHECK(scr() == GIII_SCR_ACCESS);
    button(GIII_BTN_DOWN);
    button(GIII_BTN_A); /* high contrast */
    CHECK(giii_shell_prefs(sh)->high_contrast);
    shot("access-high-contrast");
    CHECK(px[160 + 120 * 320] == 0x0000);
    /* larger text: touch targets double too */
    tap_row("文字を大きく");
    CHECK(giii_shell_prefs(sh)->scale == 2);
    shot("access-large-text");
    CHECK(tap_row("左手で操作"));
    int16_t bx, by, hx, hy;
    giii_shell_nav_point(sh, 0, &bx, &by);
    giii_shell_nav_point(sh, 1, &hx, &hy);
    CHECK(bx > hx); /* Back moved to the right */
    shot("access-left-handed");
    nav(0);
    CHECK(scr() == GIII_SCR_SETTINGS);
    giii_shell_home(sh); /* the power key */
    CHECK(scr() == GIII_SCR_HOME);
    /* quick settings: volume and brightness */
    nav(2);
    CHECK(scr() == GIII_SCR_QUICK);
    tap_part("音量", 2);
    CHECK(w.volume == 70);
    tap_part("明るさ", 1);
    CHECK(w.brightness == 60);
    shot("quick");
}

static void test_search_keyboard_and_external_text(void)
{
    world();
    w.inst[w.ninst++] =
        pkg("dev.giiicon.samples.puzzle", "Puzzle", GIII_SH_APP, GIII_TRUST_OFFICIAL);
    w.inst[w.ninst++] =
        pkg("dev.giiicon.samples.retro", "Retro", GIII_SH_THEME, GIII_TRUST_OFFICIAL);
    w.inst[w.ninst++] = pkg("dev.example.nihongo", "ねこ", GIII_SH_APP, GIII_TRUST_UNSIGNED);
    giii_shell_prefs_t p = {.lang = GIII_LANG_JA, .scale = 1, .first_run_done = true};
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(tap_row("ライブラリ"));
    int16_t x, y;                              /* tabs: "テーマ" is the 3rd quarter of the row */
    CHECK(giii_shell_find(sh, "", 0, &x, &y)); /* first actionable row = tabs */
    touch((int16_t)(320 * 5 / 8), y);
    CHECK(has_row("Retro") && !has_row("Puzzle"));
    touch((int16_t)(320 / 8), y); /* back to all */
    CHECK(tap_row("検索"));
    CHECK(scr() == GIII_SCR_KEYBOARD);
    giii_input_event_t t = {.kind = GIII_IN_TEXT};
    (void)snprintf(t.text, sizeof(t.text), "Puz"); /* an external keyboard or the PC */
    giii_shell_input(sh, &t);
    shot("keyboard");
    button(GIII_KEY_ENTER);
    CHECK(scr() == GIII_SCR_LIBRARY && has_row("Puzzle") && !has_row("Retro"));
    /* kana on the 12-key: な four times is ね, then か five times is こ */
    CHECK(tap_row("検索"));
    for (int i = 0; i < 4; i++) {
        button(GIII_KEY_BACKSPACE);
    }
    int16_t sx, sy;
    CHECK(giii_shell_keyboard_find(sh, "かな", &sx, &sy));
    touch(sx, sy);
    shot("keyboard-kana");
    CHECK(giii_shell_keyboard_find(sh, "な", &sx, &sy));
    for (int i = 0; i < 4; i++)
        touch(sx, sy);
    CHECK(giii_shell_keyboard_find(sh, "か", &sx, &sy));
    for (int i = 0; i < 5; i++)
        touch(sx, sy);
    /* ゛ on the last one, and the same key after a pause starts a new character */
    CHECK(giii_shell_keyboard_find(sh, "゛゜小", &sx, &sy));
    touch(sx, sy);
    CHECK(giii_shell_keyboard_find(sh, "か", &sx, &sy));
    giii_shell_tick(sh, now += 1000001);
    touch(sx, sy);
    shot("keyboard-kana-typed");
    button(GIII_KEY_ENTER);
    CHECK(has_row("ねごか") && !has_row("Puzzle"));
    /* letters: the whole QWERTY on one page, shift for one letter */
    CHECK(tap_row("検索"));
    for (int i = 0; i < 4; i++)
        button(GIII_KEY_BACKSPACE);
    CHECK(giii_shell_keyboard_find(sh, "abc", &sx, &sy));
    touch(sx, sy);
    CHECK(!giii_shell_keyboard_find(sh, "あ", &sx, &sy));
    CHECK(giii_shell_keyboard_find(sh, "↑", &sx, &sy));
    touch(sx, sy);
    shot("keyboard-shift");
    const char *word[] = {"P", "u", "z"};
    for (int i = 0; i < 3; i++) {
        CHECK(giii_shell_keyboard_find(sh, word[i], &sx, &sy));
        touch(sx, sy);
    }
    CHECK(giii_shell_keyboard_find(sh, "123", &sx, &sy));
    touch(sx, sy);
    shot("keyboard-symbols");
    CHECK(giii_shell_keyboard_find(sh, "#+=", &sx, &sy));
    touch(sx, sy);
    CHECK(giii_shell_keyboard_find(sh, "~", &sx, &sy));
    CHECK(giii_shell_keyboard_find(sh, "abc", &sx, &sy));
    touch(sx, sy);
    button(GIII_KEY_ENTER);
    CHECK(has_row("Puzzle") && !has_row("Retro"));
    giii_shell_home(sh);
    CHECK(scr() == GIII_SCR_HOME);
}

static void test_messages_people_understand(void)
{
    world();
    giii_shell_prefs_t p = {.lang = GIII_LANG_JA, .scale = 1, .first_run_done = true};
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    giii_shell_notify(sh, GIII_ERR_UNAVAILABLE, "sd");
    giii_shell_notify(sh, GIII_ERR_CORRUPT, "Puzzle");
    giii_shell_notify(sh, GIII_ERR_DENIED, "Hello");
    giii_shell_notify(sh, 0, "battery");
    giii_shell_notify(sh, GIII_ERR_TIMEOUT, "network");
    const giii_shell_note_t *notes;
    CHECK(giii_shell_notes(sh, &notes) == 5);
    CHECK_CONTAINS(notes[0].text, "SD カード");
    CHECK_CONTAINS(notes[1].text, "Puzzle が壊れています");
    CHECK_CONTAINS(notes[2].text, "署名が合いません");
    CHECK_CONTAINS(notes[3].text, "電池");
    CHECK_CONTAINS(notes[4].text, "ネットワーク");
    CHECK(has_row("お知らせ"));
    shot("home-notifications");
    CHECK(tap_row("お知らせ"));
    shot("notifications");
    CHECK(tap_row("SD カード"));
    CHECK(scr() == GIII_SCR_STORAGE); /* the message leads to what fixes it */

    /* privacy: what is in use, what runs in the background, per-app permissions */
    w.st.camera_in_use = true;
    w.perms[0] = (giii_sh_app_perms_t){
        .perms = GIII_PERM_CAMERA | GIII_PERM_NETWORK, .background = true, .running = true};
    (void)snprintf(w.perms[0].app, sizeof(w.perms[0].app), "dev.example.cam");
    w.nperms = 1;
    giii_shell_home(sh);
    CHECK(tap_row("設定") && tap_row("プライバシー"));
    CHECK(has_row("使用中"));
    shot("privacy");
    CHECK(px[56 + 10 * 320] == giii_rgb(235, 72, 60)); /* camera indicator in the status bar */
    /* rows: the background app's "stop", then its permissions entry */
    button(GIII_BTN_DOWN);
    button(GIII_BTN_A);
    CHECK(scr() == GIII_SCR_APP_PERMS);
    CHECK(tap_row("カメラ"));
    CHECK(w.revoked == GIII_PERM_CAMERA);
    giii_shell_destroy(sh);
    sh = NULL;
}

/* #11: a native package needs its own consent (Native Trust) before it is installed. */
static void test_native_needs_its_own_consent(void)
{
    world();
    w.cat[3] = pkg("dev.example.emulator", "Emulator", GIII_SH_APP, GIII_TRUST_NATIVE);
    w.ncat = 4;
    w.st.wifi = 2;
    boot();
    giii_shell_prefs_t p = *giii_shell_prefs(sh);
    p.first_run_done = true;
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(tap_row("ストア") && tap_row("Emulator"));
    CHECK(has_row("ネイティブ"));
    CHECK(tap_row("入手する"));
    CHECK(scr() == GIII_SCR_CONFIRM && has_row("サンドボックスの外"));
    CHECK(w.ninst == 0 && w.native_consents == 0); /* nothing yet */
    shot("native-consent");
    CHECK(tap_row("次へ"));
    CHECK(tap_row("実行する"));
    CHECK(w.native_consents == 1 && strcmp(w.consented, "dev.example.emulator") == 0);
    CHECK(w.ninst == 1 && scr() == GIII_SCR_DETAIL);
    /* cancelling instead installs nothing */
    world();
    w.cat[0] = pkg("dev.example.dsp", "DSP", GIII_SH_APP, GIII_TRUST_NATIVE);
    w.ncat = 1;
    w.st.wifi = 2;
    boot();
    p = *giii_shell_prefs(sh);
    p.first_run_done = true;
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(tap_row("ストア") && tap_row("DSP") && tap_row("入手する"));
    CHECK(tap_row("やめる"));
    CHECK(w.ninst == 0 && w.native_consents == 0);
    /* the crash guard disabled it: no launch, the owner re-enables it after two steps */
    world();
    w.inst[w.ninst] = pkg("dev.example.emulator", "Emulator", GIII_SH_APP, GIII_TRUST_NATIVE);
    w.inst[w.ninst].installed = true;
    w.inst[w.ninst++].crashed = true;
    boot();
    p = *giii_shell_prefs(sh);
    p.first_run_done = true;
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(tap_row("ライブラリ") && tap_row("Emulator"));
    CHECK(has_row("起動しないようにしています") && !has_row("起動する"));
    shot("native-crashed");
    CHECK(tap_row("もう一度有効にする"));
    CHECK(scr() == GIII_SCR_CONFIRM && has_row("再び無効"));
    CHECK(tap_row("次へ") && tap_row("実行する"));
    CHECK(w.native_enables == 1 && scr() == GIII_SCR_DETAIL);
    CHECK(!has_row("起動しないようにしています") && has_row("起動する"));
}

static void enter_text(const char *str)
{
    giii_input_event_t ev = {.kind = GIII_IN_TEXT};
    (void)snprintf(ev.text, sizeof(ev.text), "%s", str);
    giii_shell_input(sh, &ev);
}

static void test_wifi_input_picker_and_hardware(void)
{
    const char *expected_password = "secret123";
    world();
    boot();
    giii_shell_prefs_t p = *giii_shell_prefs(sh);
    p.first_run_done = true;
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(tap_row("設定") && tap_row("無線") && tap_row("隠しネットワークを入力"));
    CHECK(w.text_active && !w.text_secret);
    enter_text("My network");
    button(GIII_KEY_ENTER);
    CHECK(scr() == GIII_SCR_KEYBOARD && w.text_secret);
    enter_text("secret123");
    /* Rendered password field must equal masking, never the literal password. */
    giii_shell_tick(sh, now += 1000001);
    giii_shell_render(sh);
    static uint16_t masked[320 * 240];
    memcpy(masked, px, sizeof(masked));
    for (int i = 0; i < 9; i++)
        button(GIII_KEY_BACKSPACE);
    enter_text("*********");
    giii_shell_tick(sh, now += 1000001);
    giii_shell_render(sh);
    CHECK(memcmp(masked, px, sizeof(masked)) == 0);
    for (int i = 0; i < 9; i++)
        button(GIII_KEY_BACKSPACE);
    enter_text("secret123");
    button(GIII_KEY_ENTER);
    CHECK(w.joins == 1 && strcmp(w.joined_ssid, "My network") == 0);
    CHECK(strcmp(w.joined_pass, expected_password) == 0 && !w.text_active);
    CHECK(scr() == GIII_SCR_WIRELESS);
    CHECK(tap_row("隠しネットワークを入力"));
    enter_text("cancelled");
    button(GIII_KEY_ENTER);
    enter_text("do not retain");
    giii_shell_home(sh);
    CHECK(w.joins == 1 && !w.text_active);
    CHECK(tap_row("設定") && tap_row("無線") && tap_row("隠しネットワークを入力"));
    enter_text("Open");
    button(GIII_KEY_ENTER);
    button(GIII_KEY_ENTER);
    CHECK(w.joins == 2 && strcmp(w.joined_pass, "") == 0);
    w.st.sd_present = true;
    giii_shell_pick(sh);
    CHECK(scr() == GIII_SCR_PICKER && tap_row("Photo"));
    CHECK(w.file_picks == 1 && strcmp(w.picked_path, "photo.bmp") == 0);
    w.nfiles = 42;
    giii_shell_pick(sh);
    shot("picker");
    CHECK(tap_row("次へ") && has_row("File38") && !has_row("Photo"));
    CHECK(tap_row("File40"));
    CHECK(w.file_picks == 2 && strcmp(w.picked_path, "file40.bmp") == 0);
    giii_shell_pick(sh);
    giii_shell_home(sh);
    CHECK(w.file_cancels == 1);
    w.st.sd_present = false;
    giii_shell_pick(sh);
    CHECK(!has_row("Photo"));
    giii_shell_home(sh);
    CHECK(tap_row("設定") && tap_row("診断") && tap_row("周辺機器の状態"));
    CHECK(scr() == GIII_SCR_HARDWARE && has_row("unavailable"));
    shot("hardware-diagnostics");
    CHECK(tap_row("touch") && w.hardware_checks == 1);
}

static void test_status_indicators_change_and_clear(void)
{
    world();
    boot();
    giii_shell_render(sh);
    uint16_t before[320 * 14];
    memcpy(before, px, sizeof(before));
    bool *indicators[] = {&w.st.camera_in_use, &w.st.mic_in_use, &w.st.usb_exposed,
                          &w.st.usb_sending};
    for (size_t i = 0; i < sizeof(indicators) / sizeof(indicators[0]); i++) {
        *indicators[i] = true;
        giii_shell_tick(sh, ++now);
        CHECK(giii_shell_render(sh));
        CHECK(memcmp(before, px, sizeof(before)) != 0);
        *indicators[i] = false;
        giii_shell_tick(sh, ++now);
        CHECK(giii_shell_render(sh));
        CHECK(memcmp(before, px, sizeof(before)) == 0);
    }
    /* an OS update being written: a band above the nav bar, moving with the percentage */
    static uint16_t clean[320 * 240], at10[320 * 240];
    memcpy(clean, px, sizeof(clean));
    w.st.os_update = 11;
    giii_shell_tick(sh, ++now);
    CHECK(giii_shell_render(sh));
    memcpy(at10, px, sizeof(at10));
    CHECK(memcmp(clean, at10, sizeof(clean)) != 0);
    giii_shell_layout_metrics_t m;
    giii_shell_layout_metrics(sh, &m);
    CHECK(m.text_violations == 0);
    w.st.os_update = 81;
    giii_shell_tick(sh, ++now);
    CHECK(giii_shell_render(sh));
    shot("os-update-progress");
    CHECK(memcmp(at10, px, sizeof(at10)) != 0);
    w.st.os_update = 0;
    giii_shell_tick(sh, ++now);
    CHECK(giii_shell_render(sh));
    CHECK(memcmp(clean, px, sizeof(clean)) == 0);
}

static void test_sd_export_requires_explicit_two_step_consent(void)
{
    world();
    boot();
    giii_shell_prefs_t prefs = *giii_shell_prefs(sh);
    prefs.first_run_done = true;
    save_fn(NULL, "shell.prefs", &prefs, sizeof(prefs));
    boot();
    w.st.sd_present = true;
    CHECK(tap_row("設定") && tap_row("USB") && tap_row("SD 全体を USB 公開"));
    CHECK(scr() == GIII_SCR_CONFIRM && has_row("個人データ"));
    CHECK(w.sd_starts == 0);
    CHECK(tap_row("次へ"));
    CHECK(scr() == GIII_SCR_CONFIRM && w.sd_starts == 0);
    giii_shell_home(sh);
    CHECK(w.sd_starts == 0 && !w.st.sd_exported);
    CHECK(tap_row("設定") && tap_row("USB") && tap_row("SD 全体を USB 公開"));
    CHECK(tap_row("次へ") && tap_row("実行する"));
    CHECK(w.sd_starts == 1 && w.st.sd_exported && scr() == GIII_SCR_USB);
    CHECK(has_row("SD の USB 公開を終了"));
    CHECK(tap_row("SD の USB 公開を終了"));
    CHECK(w.sd_stops == 1 && !w.st.sd_exported);
    w.sd_error = GIII_ERR_UNAVAILABLE;
    CHECK(tap_row("SD 全体を USB 公開") && tap_row("次へ") && tap_row("実行する"));
    CHECK(w.sd_starts == 2 && !w.st.sd_exported && scr() == GIII_SCR_USB);
    CHECK(has_row("SD 全体を USB 公開"));
    w.sd_error = GIII_OK;
    w.st.sd_present = false;
    giii_shell_tick(sh, ++now);
    const giii_shell_row_t *rows;
    size_t n = giii_shell_rows(sh, &rows);
    bool disabled = false;
    for (size_t i = 0; i < n; i++)
        if (strstr(rows[i].title, "SD 全体を USB 公開"))
            disabled = rows[i].disabled;
    CHECK(disabled);
}

static void test_sd_format_requires_explicit_two_step_consent(void)
{
    world();
    giii_shell_prefs_t prefs = {.lang = GIII_LANG_JA, .scale = 1, .first_run_done = true};
    save_fn(NULL, "shell.prefs", &prefs, sizeof(prefs));
    boot();
    w.st.sd_present = false; /* an unreadable card is not mounted, yet can be formatted */
    CHECK(tap_row("設定") && tap_row("ストレージ") && tap_row("SD カードを初期化"));
    CHECK(scr() == GIII_SCR_CONFIRM && has_row("バックアップも消えます"));
    shot("sd-format-confirm");
    CHECK(tap_row("次へ"));
    giii_shell_home(sh);
    CHECK(w.sd_formats == 0);
    CHECK(tap_row("設定") && tap_row("ストレージ") && tap_row("SD カードを初期化"));
    CHECK(tap_row("次へ") && tap_row("実行する"));
    CHECK(w.sd_formats == 1 && w.st.sd_present && scr() == GIII_SCR_STORAGE);
    w.sd_error = GIII_ERR_DENIED; /* write-protected: told, nothing else changes */
    CHECK(tap_row("SD カードを初期化") && tap_row("次へ") && tap_row("実行する"));
    CHECK(w.sd_formats == 2 && scr() == GIII_SCR_STORAGE);
    w.sd_error = GIII_OK;
    w.st.sd_exported = true; /* the PC owns the card */
    giii_shell_tick(sh, ++now);
    const giii_shell_row_t *rows;
    size_t n = giii_shell_rows(sh, &rows);
    bool disabled = false;
    for (size_t i = 0; i < n; i++)
        if (strstr(rows[i].title, "SD カードを初期化"))
            disabled = rows[i].disabled;
    CHECK(disabled);
}

static void test_every_screen_has_four_layout_variants(void)
{
    world();
    giii_shell_prefs_t p = {.lang = GIII_LANG_JA, .scale = 1, .first_run_done = true};
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(giii_shell_open(sh, GIII_SCR_SETTINGS));
    const giii_shell_row_t *rows;
    size_t n = giii_shell_rows(sh, &rows);
    static char titles[20][256];
    CHECK(n <= 20);
    for (size_t i = 0; i < n; i++)
        (void)snprintf(titles[i], sizeof(titles[i]), "%s", rows[i].title);
    for (size_t i = 0; i < n; i++) {
        CHECK(giii_shell_open(sh, GIII_SCR_SETTINGS));
        CHECK(tap_row(titles[i]));
        shot(giii_shell_screen_name(scr()));
    }
    w.nperms = 1;
    (void)snprintf(w.perms[0].app, sizeof(w.perms[0].app), "dev.giiicon.samples.puzzle");
    w.perms[0].perms = GIII_PERM_NETWORK;
    CHECK(giii_shell_open(sh, GIII_SCR_SETTINGS));
    CHECK(tap_row("プライバシー") && tap_row("dev.giiicon.samples.puzzle"));
    shot("app-permissions");
    w.inst[w.ninst++] = w.cat[2];
    w.inst[0].installed = true;
    CHECK(giii_shell_open(sh, GIII_SCR_LIBRARY));
    CHECK(tap_row("Night") && tap_row("適用する"));
    CHECK(scr() == GIII_SCR_PROFILE_PLAN);
    shot("profile-plan");
    CHECK(tap_row("有効にする") && scr() == GIII_SCR_PROFILE_TRY);
    shot("profile-trial");
    giii_shell_home(sh);
    static const char choices[][48] = {"Viewer / 表示", "Editor / 編集"};
    giii_shell_choose(sh, "Choose a viewer / 表示するアプリを選ぶ", choices, 2);
    shot("share-chooser");
    giii_shell_home(sh);
    CHECK(giii_shell_open(sh, GIII_SCR_SETTINGS));
    CHECK(tap_row("拡張機能") && tap_row("Alternative Home"));
    giii_shell_home(sh);
    CHECK(scr() == GIII_SCR_LAUNCHER_TRY);
    shot("launcher-trial");
    for (int i = 1; i < GIII_SCR_COUNT; i++) {
        if (!screens_seen[i])
            (void)fprintf(stderr, "missing screenshot: %s\n", giii_shell_screen_name(i));
        CHECK(screens_seen[i]);
    }
}

static int green_pixels(void)
{
    int n = 0;
    for (size_t i = 0; i < sizeof(capture_px) / sizeof(capture_px[0]); i++)
        n += capture_px[i] == ICON_GREEN;
    return n;
}

/* A package's own image replaces the colour and first letter: on Home, in the Library and on
 * its page; magenta stays transparent, and without one nothing changes. Its page also says
 * what it is. */
static void test_package_icon_and_description(void)
{
    for (size_t i = 0; i < sizeof(icon_px) / sizeof(icon_px[0]); i++)
        icon_px[i] = i % 48 < 8 ? 0xF81F : ICON_GREEN; /* a transparent band at the left */
    for (int with = 0; with < 2; with++) {
        world();
        w.icons = with == 1;
        w.inst[0] = w.cat[0];
        w.inst[0].installed = true;
        w.ninst = 1;
        giii_shell_prefs_t p = {.lang = GIII_LANG_JA, .scale = 1, .first_run_done = true};
        (void)snprintf(p.recent[0], sizeof(p.recent[0]), "dev.giiicon.samples.puzzle");
        save_fn(NULL, "shell.prefs", &p, sizeof(p));
        boot();
        CHECK(scr() == GIII_SCR_HOME);
        shot(with ? "home-icon" : "home-letter");
        int home = green_pixels();
        CHECK(with ? home == 40 * 48 : home == 0); /* drawn 1:1, the band left out */
        CHECK(giii_shell_open(sh, GIII_SCR_LIBRARY) && has_row("Puzzle"));
        shot(with ? "library-icon" : "library-letter");
        CHECK(with ? green_pixels() > 0 : green_pixels() == 0);
        CHECK(tap_row("Puzzle") && scr() == GIII_SCR_DETAIL);
        CHECK(has_row("絵をそろえるパズル") ==
              (with == 1)); /* what it is, in the owner's language */
        shot(with ? "detail-icon" : "detail-letter");
        CHECK(with ? green_pixels() > 0 : green_pixels() == 0);
    }
}

/* Getting a package only starts the download: the notice says so, never "done" (the
 * firmware tells the real result when it is installed). */
static void test_get_says_it_started_not_done(void)
{
    world();
    w.st.wifi = 2;
    giii_shell_prefs_t p = {.lang = GIII_LANG_JA, .scale = 1, .first_run_done = true};
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(giii_shell_open(sh, GIII_SCR_CATALOG) && tap_row("Puzzle") && tap_row("入手する"));
    giii_shell_home(sh);
    CHECK(tap_row("お知らせ") && scr() == GIII_SCR_NOTIFY);
    CHECK(has_row("ダウンロードしています") && !has_row("完了しました"));
    giii_shell_notify(sh, 0, "Puzzle"); /* the firmware: installed */
    const giii_shell_row_t *rows;
    size_t n = giii_shell_rows(sh, &rows);
    CHECK(n >= 2 && strstr(rows[0].title, "完了しました") != NULL); /* newest on top */
}

/* An update installed in the background (Wi-Fi store): the open page stops offering it. */
static void test_installed_update_clears_the_button(void)
{
    world();
    w.inst[0] = w.cat[0];
    w.inst[0].installed = true;
    w.inst[0].update_available = true; /* 1.0.0 installed, a newer one in the catalog */
    w.ninst = 1;
    giii_shell_prefs_t p = {.lang = GIII_LANG_JA, .scale = 1, .first_run_done = true};
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(giii_shell_open(sh, GIII_SCR_LIBRARY) && tap_row("Puzzle"));
    CHECK(scr() == GIII_SCR_DETAIL && has_row("更新する"));
    (void)snprintf(w.inst[0].version, sizeof(w.inst[0].version), "1.1.0");
    w.inst[0].update_available = false; /* the store installed it */
    giii_shell_packages_changed(sh);
    CHECK(scr() == GIII_SCR_DETAIL && !has_row("更新する") && has_row("1.1.0"));
}

/* A copy from another author (USB) is not "updated": the library's own copy replaces it only
 * after two steps that say the old saves are set aside. */
static void test_other_publisher_is_replaced_with_consent(void)
{
    world();
    w.inst[0] = w.cat[0];
    w.inst[0].installed = true;
    w.inst[0].other_publisher = true;
    w.ninst = 1;
    giii_shell_prefs_t p = {.lang = GIII_LANG_JA, .scale = 1, .first_run_done = true};
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    boot();
    CHECK(giii_shell_open(sh, GIII_SCR_LIBRARY) && tap_row("Puzzle"));
    CHECK(!has_row("更新する") && has_row("別の作者") && tap_row("ライブラリの版に置き換える"));
    CHECK(scr() == GIII_SCR_CONFIRM && has_row("退避"));
    CHECK(w.replaces == 0);
    now += 1000000;
    CHECK(tap_row("次へ"));
    now += 1000000;
    CHECK(tap_row("実行する") && w.replaces == 1);
}

static void test_wifi_scan_selection_and_failures(void)
{
    const char *expected_password = "pass1234";
    for (uint8_t lang = 0; lang < 2; lang++) {
        for (uint8_t scale = 1; scale <= 2; scale++) {
            world();
            giii_shell_prefs_t prefs = {.lang = lang, .scale = scale, .first_run_done = true};
            save_fn(NULL, "shell.prefs", &prefs, sizeof(prefs));
            boot();
            w.naps = 3;
            (void)snprintf(w.aps[0].ssid, sizeof(w.aps[0].ssid),
                           "12345678901234567890123456789012");
            (void)snprintf(w.aps[1].ssid, sizeof(w.aps[1].ssid), "日本語ネットワーク");
            (void)snprintf(w.aps[2].ssid, sizeof(w.aps[2].ssid), "Open network");
            w.aps[0].rssi = -47;
            w.aps[1].rssi = -80;
            w.aps[2].rssi = -65;
            w.aps[2].open = true;
            const char *wireless = lang == GIII_LANG_JA ? "無線" : "Wireless";
            const char *scan = lang == GIII_LANG_JA ? "周囲の Wi-Fi を探す" : "Scan nearby Wi-Fi";
            const char *hidden =
                lang == GIII_LANG_JA ? "隠しネットワークを入力" : "Enter hidden network";
            CHECK(giii_shell_open(sh, GIII_SCR_SETTINGS) && tap_row(wireless));
            w.scan_result = GIII_ERR_AGAIN;
            CHECK(tap_row(scan) && w.scans == 1);
            CHECK(!has_row(w.aps[0].ssid));
            if (lang == GIII_LANG_JA && scale == 1)
                shot("wifi-scan-waiting");
            else
                check_layout();
            w.scan_result = GIII_OK;
            giii_shell_tick(sh, now += 1000000);
            CHECK(has_row(w.aps[0].ssid) && has_row(w.aps[1].ssid));
            CHECK(has_row(lang == GIII_LANG_JA ? "鍵付き" : "Secured"));
            CHECK(has_row(lang == GIII_LANG_JA ? "公開" : "Open"));
            /* Completion brings the first AP into view before a user searches or taps. */
            static uint16_t before_find[320 * 240];
            giii_shell_render(sh);
            memcpy(before_find, px, sizeof(before_find));
            int16_t ap_x, ap_y;
            CHECK(giii_shell_find(sh, w.aps[0].ssid, 0, &ap_x, &ap_y));
            CHECK(ap_y >= 20 && ap_y < 240);
            giii_shell_render(sh);
            CHECK(memcmp(before_find, px, sizeof(before_find)) == 0);
            if (lang == GIII_LANG_JA && scale == 1)
                shot_with_focus("wifi-scan-results", w.aps[0].ssid);
            else {
                giii_shell_render(sh);
                check_layout();
            }
            /* Periodic result refresh must preserve the user's subsequent scroll. */
            CHECK(giii_shell_find(sh, hidden, 0, &ap_x, &ap_y));
            giii_shell_render(sh);
            memcpy(before_find, px, sizeof(before_find));
            giii_shell_tick(sh, now += 1000000);
            giii_shell_render(sh);
            CHECK(memcmp(before_find, px, sizeof(before_find)) == 0);
            CHECK(tap_row(w.aps[0].ssid));
            CHECK(scr() == GIII_SCR_KEYBOARD && w.text_secret);
            enter_text("pass1234");
            if (lang == GIII_LANG_JA && scale == 1)
                shot("wifi-scan-password");
            else {
                giii_shell_render(sh);
                check_layout();
            }
            button(GIII_KEY_ENTER);
            CHECK(w.joins == 1 && strcmp(w.joined_ssid, w.aps[0].ssid) == 0);
            CHECK(strcmp(w.joined_pass, expected_password) == 0 && !w.text_active);
            CHECK(tap_row(w.aps[1].ssid));
            enter_text("utf8pass");
            button(GIII_KEY_ENTER);
            CHECK(w.joins == 2 && strcmp(w.joined_ssid, w.aps[1].ssid) == 0);
            CHECK(tap_row(w.aps[2].ssid));
            CHECK(w.joins == 3 && strcmp(w.joined_pass, "") == 0 && !w.text_secret);
            CHECK(tap_row(hidden));
            enter_text("Hidden network");
            button(GIII_KEY_ENTER);
            CHECK(w.text_secret);
            enter_text("hiddenpass");
            button(GIII_KEY_ENTER);
            CHECK(w.joins == 4 && strcmp(w.joined_ssid, "Hidden network") == 0);
            w.join_error = GIII_ERR_DENIED;
            CHECK(tap_row(w.aps[0].ssid));
            enter_text("wrongpass");
            button(GIII_KEY_ENTER);
            CHECK(w.joins == 5 && !w.text_active);
            const giii_shell_note_t *notes;
            CHECK(giii_shell_notes(sh, &notes) > 0);
            if (lang == GIII_LANG_JA && scale == 1)
                shot("wifi-connect-failure");
            w.scan_error = GIII_ERR_IO;
            CHECK(tap_row(scan) && w.scans == 2);
            CHECK(giii_shell_notes(sh, &notes) > 0);
            if (lang == GIII_LANG_JA && scale == 1)
                shot("wifi-scan-failure");
        }
    }
    /* First-run Wi-Fi uses the same picker without requiring completed setup. */
    world();
    boot();
    CHECK(tap_row("日本語") && tap_row("次へ") && tap_row("次へ"));
    w.naps = 1;
    (void)snprintf(w.aps[0].ssid, sizeof(w.aps[0].ssid), "First-run network");
    w.aps[0].rssi = -60;
    CHECK(tap_row("周囲の Wi-Fi を探す"));
    CHECK(tap_row(w.aps[0].ssid) && w.text_secret);
    enter_text("firstrunpass");
    button(GIII_KEY_ENTER);
    CHECK(w.joins == 1 && strcmp(w.joined_ssid, "First-run network") == 0);
    CHECK(scr() == GIII_SCR_FIRST_RUN && !giii_shell_prefs(sh)->first_run_done);
    shot("first-run-wifi-scan");
}

static void password_toggle(const char *label)
{
    int16_t x, y;
    CHECK(giii_shell_keyboard_find(sh, label, &x, &y));
    touch(x, y);
    CHECK(w.text_active && w.text_secret);
}

static void begin_hidden_password(void)
{
    CHECK(giii_shell_open(sh, GIII_SCR_SETTINGS));
    CHECK(tap_row("無線") && tap_row("隠しネットワークを入力"));
    enter_text("Private network");
    button(GIII_KEY_ENTER);
    CHECK(scr() == GIII_SCR_KEYBOARD && w.text_active && w.text_secret);
    int16_t x, y;
    CHECK(giii_shell_keyboard_find(sh, "表示", &x, &y));
}

static void test_password_visibility_and_redacted_capture(void)
{
    world();
    giii_shell_prefs_t prefs = {.lang = GIII_LANG_JA, .scale = 1, .first_run_done = true};
    save_fn(NULL, "shell.prefs", &prefs, sizeof(prefs));
    boot();
    begin_hidden_password();
    static uint16_t transient[320 * 240], masked[320 * 240], revealed[320 * 240];
    giii_canvas_t capture;
    CHECK(giii_canvas_init(&capture, capture_px, 320, 240, 320) == GIII_OK);
    enter_text("ab猫");
    giii_shell_render(sh);
    memcpy(transient, px, sizeof(transient));
    CHECK(giii_shell_capture(sh, &capture));
    memcpy(masked, capture_px, sizeof(masked));
    const size_t field_start = (size_t)20 * 320, field_bytes = (size_t)24 * 320 * sizeof(uint16_t);
    CHECK(memcmp(transient + field_start, masked + field_start, field_bytes) != 0);
    for (int i = 0; i < 3; i++)
        button(GIII_KEY_BACKSPACE);
    enter_text("zz猫");
    giii_shell_render(sh);
    CHECK(memcmp(transient + field_start, px + field_start, field_bytes) == 0);
    giii_shell_tick(sh, now += 1000001);
    giii_shell_render(sh);
    CHECK(memcmp(masked + field_start, px + field_start, field_bytes) == 0);
    password_toggle("表示");
    giii_shell_render(sh);
    memcpy(revealed, px, sizeof(revealed));
    CHECK(memcmp(revealed + field_start, masked + field_start, field_bytes) != 0);
    CHECK(giii_shell_capture(sh, &capture));
    CHECK(memcmp(capture_px + field_start, masked + field_start, field_bytes) == 0);
    CHECK(memcmp(capture_px + field_start, revealed + field_start, field_bytes) != 0);
    giii_shell_render(sh);
    CHECK(memcmp(px, revealed, sizeof(revealed)) == 0);
    shot("password-revealed-redacted");
    password_toggle("隠す");
    giii_shell_render(sh);
    CHECK(memcmp(px + field_start, masked + field_start, field_bytes) == 0);
    password_toggle("表示");
    nav(0);
    CHECK(!w.text_active && !w.text_secret && w.joins == 0);
    begin_hidden_password();
    enter_text("xy犬");
    password_toggle("表示");
    giii_shell_home(sh);
    CHECK(!w.text_active && !w.text_secret && w.joins == 0);
    begin_hidden_password();
    button(GIII_KEY_ENTER);
    CHECK(w.joins == 1 && w.joined_pass[0] == '\0' && !w.text_active);
    begin_hidden_password();
    giii_shell_home(sh);
}

int main(void)
{
    RUN(test_password_visibility_and_redacted_capture);
    RUN(test_wifi_input_picker_and_hardware);
    RUN(test_status_indicators_change_and_clear);
    RUN(test_sd_export_requires_explicit_two_step_consent);
    RUN(test_sd_format_requires_explicit_two_step_consent);
    RUN(test_first_user_task_path);
    RUN(test_offline_without_sd_reaches_recovery_by_touch);
    RUN(test_broken_theme_keeps_system_paths);
    RUN(test_destructive_needs_two_slow_steps);
    RUN(test_controller_only_and_accessibility);
    RUN(test_search_keyboard_and_external_text);
    RUN(test_messages_people_understand);
    RUN(test_native_needs_its_own_consent);
    RUN(test_wifi_scan_selection_and_failures);
    RUN(test_every_screen_has_four_layout_variants);
    RUN(test_package_icon_and_description);
    RUN(test_get_says_it_started_not_done);
    RUN(test_installed_update_clears_the_button);
    RUN(test_other_publisher_is_replaced_with_consent);
    TEST_EXIT();
}
