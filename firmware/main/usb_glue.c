#include "usb_glue.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "diskio_impl.h"
#include "diskio_wl.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "giii/buildinfo.h"
#include "giii/gfx/font.h"
#include "giii/pkg/pkgmgr.h"
#include "giii/sdk.h"
#include "giii/usb/esp.h"
#include "giii/usb/msc.h"
#include "giii/usb/otg.h"
#include "giii/usb/server.h"
#include "lua_glue.h"
#include "native_glue.h"
#include "ota_glue.h"
#include "otg_glue.h"
#include "sd_glue.h"
#include "sdkconfig.h"
#include "shell_glue.h"

static const char *TAG = "giii.usb";

static usb_glue_config_t s_cfg;
static giii_usb_server_t *s_srv; /* heap */
static giii_pkgmgr_t *s_pm;      /* heap */
static bool s_was_connected;
static bool s_sd_pending;
static int64_t s_sd_since;
static bool sd_app_reclaimed(const giii_app_instance_t *app)
{
    return app == NULL || !app->used ||
           ((app->state == GIII_APP_STOPPED || app->state == GIII_APP_FAILED) &&
            app->rt_state == NULL && app->mem_granted == 0);
}
static portMUX_TYPE s_log_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_orig_vprintf;
static giii_launch_info_t *s_run_info;    /* the app RUN started; its descriptor must outlive it */
static giii_launch_info_t *s_reload_info; /* scratch for a hot reload (#10) */
static giii_owner_t s_run_owner = GIII_OWNER_NONE;

/* --- prompt UI ------------------------------------------------------------------------------ */

typedef enum { PROMPT_NONE, PROMPT_SERVER, PROMPT_MSC, PROMPT_IMPORT } prompt_src_t;

static struct {
    uint8_t src;
    uint32_t token;
    uint8_t ask;
    giii_canvas_t canvas;
    uint16_t *px;
    uint16_t layer;
    uint32_t deny_token; /* server prompt to decline from the loop (UI busy) */
    int64_t shown_at;    /* taps this soon after the prompt appeared were aimed at the app */
} s_ui;

static const char *ask_title(uint8_t ask)
{
    switch (ask) {
    case GIII_USB_ASK_PAIR:
        return "このPCを許可しますか？";
    case GIII_USB_ASK_DEV:
        return "開発者セッションを開始しますか？";
    case GIII_USB_ASK_DEV_NATIVE:
        return "開発者セッション（ネイティブコードも許可）を開始しますか？";
    case GIII_USB_ASK_INSTALL:
        return "インストールしますか？";
    case GIII_USB_ASK_INSTALL_UNSIGNED:
        return "署名のないパッケージです。インストールしますか？";
    case GIII_USB_ASK_INSTALL_NATIVE:
        return "ネイティブコードを含みます。サンドボックスの外で動きます。この作者を信頼しますか？";
    case GIII_USB_ASK_UNINSTALL:
        return "削除しますか？";
    case GIII_USB_ASK_EXPORT:
        return "アプリのデータをPCに送りますか？";
    case GIII_USB_ASK_RESTORE:
        return "アプリのデータを置き換えますか？";
    case GIII_USB_ASK_OS_UPDATE:
        return "OSを更新しますか？確認できるまで前のOSを残します";
    case GIII_USB_ASK_OS_KEY:
        return "OSの署名鍵を変更しますか？";
    case GIII_USB_ASK_SETTINGS_EXPORT:
        return "この端末の設定をPCに送りますか？（パスワード・鍵・端末IDは含みません）";
    default:
        return "PCにUSBドライブとして接続しますか？";
    }
}

#define BTN_Y 172
#define BTN_H 48
#define DENY_X 20
#define ALLOW_X 166
#define BTN_W 134

/* A filled rectangle with rounded corners (the shell's built-in look, #22). */
static void fill_round(giii_canvas_t *c, giii_rect_t b, int rad, giii_color_t color)
{
    for (int yy = 0; yy < b.h; yy++) {
        int inset = 0;
        int dy = yy < rad ? rad - yy : yy >= b.h - rad ? yy - (b.h - rad - 1) : 0;
        if (dy > 0) {
            int dx = 0;
            while ((dx + 1) * (dx + 1) + dy * dy <= rad * rad) {
                dx++;
            }
            inset = rad - dx;
        }
        giii_fill_rect(c,
                       (giii_rect_t){(int16_t)(b.x + inset), (int16_t)(b.y + yy),
                                     (int16_t)(b.w - 2 * inset), 1},
                       color);
    }
}

static void pill(giii_canvas_t *c, int16_t x, giii_color_t bg, giii_color_t fg, const char *label)
{
    fill_round(c, (giii_rect_t){x, BTN_Y, BTN_W, BTN_H}, BTN_H / 2, bg);
    const giii_font_t *f = giii_font_builtin();
    giii_text_style_t st = {.font = f, .color = fg};
    int tw = giii_text_width(f, label, strlen(label));
    giii_draw_text(c,
                   (giii_rect_t){(int16_t)(x + (BTN_W - tw) / 2),
                                 (int16_t)(BTN_Y + (BTN_H - f->height) / 2), (int16_t)tw,
                                 (int16_t)(f->height + 2)},
                   &st, label, strlen(label));
}

static void ui_show(uint8_t src, uint8_t ask, uint32_t token, const char *subject,
                    const char *detail)
{
    s_ui.src = src;
    s_ui.ask = ask;
    s_ui.token = token;
    s_ui.shown_at = esp_timer_get_time();
    ESP_LOGW(TAG, "prompt: %s %s (%s)", ask_title(ask), subject, detail);
    if (s_cfg.comp == NULL || s_ui.px == NULL) {
        return;
    }
    giii_canvas_t *c = &s_ui.canvas;
    bool danger = ask == GIII_USB_ASK_INSTALL_NATIVE || ask == GIII_USB_ASK_DEV_NATIVE ||
                  ask == GIII_USB_ASK_OS_KEY;
    const giii_color_t bg = giii_rgb(6, 7, 8), card = giii_rgb(26, 28, 33),
                       fg = giii_rgb(242, 240, 235), sub = giii_rgb(170, 167, 160),
                       accent = giii_rgb(255, 106, 26), red = giii_rgb(235, 72, 60);
    giii_fill(c, bg);
    fill_round(c, (giii_rect_t){8, 8, 304, 224}, 18, card);
    /* a round "USB" badge, then what is asked */
    fill_round(c, (giii_rect_t){20, 20, 36, 36}, 18, danger ? red : accent);
    const giii_font_t *f = giii_font_builtin();
    giii_text_style_t badge = {.font = f, .color = bg};
    giii_draw_text(c,
                   (giii_rect_t){27, (int16_t)(38 - f->height / 2), 26, (int16_t)(f->height + 2)},
                   &badge, "USB", 3);
    giii_text_style_t title = {.font = f, .color = fg, .wrap = true, .line_gap = 2};
    giii_draw_text(c, (giii_rect_t){64, 22, 236, 40}, &title, ask_title(ask),
                   strlen(ask_title(ask)));
    char text[320];
    (void)snprintf(text, sizeof(text), "%s\n%s", subject, detail);
    giii_text_style_t body = {.font = f, .color = sub, .wrap = true, .line_gap = 2};
    giii_draw_text(c, (giii_rect_t){20, 66, 280, (int16_t)(BTN_Y - 66 - 22)}, &body, text,
                   strlen(text));
    giii_text_style_t hint = {.font = f, .color = sub};
    const char *h = "電源ボタンでも拒否できます";
    giii_draw_text(
        c, (giii_rect_t){20, (int16_t)(BTN_Y - f->height - 6), 280, (int16_t)(f->height + 2)},
        &hint, h, strlen(h));
    pill(c, DENY_X, giii_rgb(38, 40, 47), fg, "拒否");
    pill(c, ALLOW_X, danger ? red : accent, danger ? 0xFFFF : bg, "許可");
    if (s_ui.layer == 0) {
        (void)giii_comp_add(s_cfg.comp, GIII_OWNER_OS, GIII_LAYER_SYSTEM, c, 0, 0, 100, -1,
                            &s_ui.layer);
    } else {
        (void)giii_comp_show(s_cfg.comp, GIII_OWNER_OS, s_ui.layer, true);
        (void)giii_comp_damage(s_cfg.comp, GIII_OWNER_OS, s_ui.layer,
                               (giii_rect_t){0, 0, 320, 240});
    }
    (void)giii_comp_compose(s_cfg.comp);
}

static void ui_hide(void)
{
    s_ui.src = PROMPT_NONE;
    if (s_cfg.comp != NULL && s_ui.layer != 0) {
        (void)giii_comp_show(s_cfg.comp, GIII_OWNER_OS, s_ui.layer, false);
        (void)giii_comp_compose(s_cfg.comp);
    }
}

giii_pkgmgr_t *usb_glue_pkgmgr(void)
{
    return s_srv != NULL ? s_pm : NULL;
}

bool usb_glue_modal(void)
{
    return s_ui.src != PROMPT_NONE;
}

/* --- server callbacks ----------------------------------------------------------------------- */

static giii_err_t tx(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    return giii_usb_esp_write(data, len);
}

static void on_confirm(void *ctx, const giii_usb_confirm_t *c)
{
    (void)ctx;
    if (s_ui.src != PROMPT_NONE || s_cfg.comp == NULL) {
        s_ui.deny_token = c->token; /* one prompt at a time; no screen, no consent */
        return;
    }
    ui_show(PROMPT_SERVER, c->ask, c->token, c->subject, c->detail);
}

static void on_withdrawn(void *ctx, uint32_t token)
{
    (void)ctx;
    if (s_ui.src == PROMPT_SERVER && s_ui.token == token) {
        ui_hide();
    }
}

/* WASM apps run from memory: the entry file of the (verified) package is read in full. */
static uint8_t *s_run_image;

static giii_err_t load_image(giii_launch_info_t *li, char *why, size_t why_len)
{
    char path[200];
    (void)snprintf(path, sizeof(path), "/packages/%s/%s/%s", li->manifest.id, li->rec.dir,
                   li->manifest.entry);
    const giii_fs_t *fs = s_pm->fs;
    giii_fs_stat_t st;
    if (fs->stat(fs->ctx, path, &st) != GIII_OK || st.size == 0 || st.size > (2u << 20)) {
        (void)snprintf(why, why_len, "entry %s missing or larger than 2 MB", li->manifest.entry);
        return GIII_ERR_NOT_FOUND;
    }
    heap_caps_free(s_run_image);
    s_run_image =
        heap_caps_malloc_prefer((size_t)st.size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    int fd = s_run_image != NULL ? fs->open(fs->ctx, path, GIII_FS_READ) : GIII_ERR_NO_MEM;
    giii_err_t err =
        fd >= 0 ? giii_fs_read_all(fs, fd, s_run_image, (size_t)st.size) : (giii_err_t)fd;
    if (fd >= 0) {
        (void)fs->close(fs->ctx, fd);
    }
    li->desc.image = s_run_image;
    li->desc.image_size = (size_t)st.size;
    return err;
}

/* Lua apps (#10) run from a bundle of the package's .lua files (and its dependencies'). */
static giii_err_t load_bundle(giii_launch_info_t *li, char *why, size_t why_len)
{
    uint8_t *img = NULL;
    size_t len = 0;
    giii_err_t err = lua_glue_bundle(s_pm, li, &img, &len, why, why_len);
    if (err == GIII_OK) {
        heap_caps_free(s_run_image);
        s_run_image = img;
        li->desc.image = img;
        li->desc.image_size = len;
    }
    return err;
}

/*
 * One app runs at a time (the descriptor and image of RUN are single buffers). Starting
 * another one ends the running one first, as a game console does; the new one starts in
 * usb_glue_poll once the old one is gone.
 */
static char s_next_run[65];
static int64_t s_next_deadline;

static giii_err_t launch_now(const char *id, char *why, size_t why_len);

static giii_err_t run_app(const char *id, bool from_usb, char *why, size_t why_len)
{
    if (s_next_run[0] != '\0') {
        (void)snprintf(s_next_run, sizeof(s_next_run), "%s", id); /* the latest wins */
        return GIII_OK;
    }
    if (s_run_owner != GIII_OWNER_NONE) {
        giii_app_instance_t *a = giii_sup_app(s_cfg.sup, s_run_owner);
        if (a != NULL && a->state != GIII_APP_STOPPED && a->state != GIII_APP_FAILED) {
            bool same = strcmp(a->desc->id, id) == 0;
            /* Home: the same app again comes back to the front, as it was */
            if (same && !from_usb && a->state != GIII_APP_STOPPING) {
                return giii_sup_bring_to_front(s_cfg.sup, s_run_owner);
            }
            /* running the same Lua app again is a hot reload (developer session, #10) */
            giii_lua_runtime_t *lrt = lua_glue_runtime();
            if (lrt != NULL && a->runtime == &lrt->runtime && same) {
                giii_err_t err = giii_pkgmgr_verify(s_pm, id, why, why_len);
                if (err == GIII_OK) {
                    err = giii_pkgmgr_launch_info(s_pm, id, s_reload_info, why, why_len);
                }
                uint8_t *img = NULL;
                size_t len = 0;
                if (err == GIII_OK) {
                    err = lua_glue_bundle(s_pm, s_reload_info, &img, &len, why, why_len);
                }
                if (err == GIII_OK) {
                    err = lua_glue_reload(s_run_owner, img, len, why, why_len);
                    heap_caps_free(img); /* the runtime keeps its own copy */
                }
                ESP_LOGI(TAG, "reload %s: %s %s", id, giii_err_name(err), err ? why : "");
                return err;
            }
            /* another app (or a new copy of this one from USB): the running one ends first */
            giii_err_t err = giii_sup_stop(s_cfg.sup, s_run_owner, GIII_OK);
            if (err != GIII_OK) {
                (void)snprintf(why, why_len, "the app started from USB is still running");
                return GIII_ERR_BUSY;
            }
            ESP_LOGI(TAG, "run %s: ending %s first", id, a->desc->id);
            (void)snprintf(s_next_run, sizeof(s_next_run), "%s", id);
            s_next_deadline = esp_timer_get_time() + 5 * 1000 * 1000;
            return GIII_OK;
        }
    }
    return launch_now(id, why, why_len);
}

/* starts the app that waited for the one before it to end */
static void run_next(int64_t now)
{
    if (s_next_run[0] == '\0') {
        return;
    }
    giii_app_instance_t *a = giii_sup_app(s_cfg.sup, s_run_owner);
    if (!sd_app_reclaimed(a)) {
        if (now < s_next_deadline) {
            return;
        }
        ESP_LOGW(TAG, "run %s: the app before it did not end", s_next_run);
        s_next_run[0] = '\0';
        return;
    }
    char id[sizeof(s_next_run)];
    (void)snprintf(id, sizeof(id), "%s", s_next_run);
    s_next_run[0] = '\0';
    char why[128] = "";
    giii_err_t err = launch_now(id, why, sizeof(why));
    if (err != GIII_OK) {
        ESP_LOGW(TAG, "run %s: %s (%s)", id, giii_err_name(err), why);
    }
}

static giii_err_t on_run(void *ctx, const char *id, char *why, size_t why_len)
{
    (void)ctx;
    return run_app(id, true, why, why_len);
}

static giii_err_t launch_now(const char *id, char *why, size_t why_len)
{
    giii_err_t err = giii_pkgmgr_verify(s_pm, id, why, why_len);
    if (err == GIII_OK) {
        err = giii_pkgmgr_launch_info(s_pm, id, s_run_info, why, why_len);
    }
    if (err == GIII_OK && (strcmp(s_run_info->manifest.runtime, "wasm") == 0 ||
                           strcmp(s_run_info->manifest.runtime, "native-elf") == 0)) {
        err = load_image(s_run_info, why, why_len);
    }
    if (err == GIII_OK && strcmp(s_run_info->manifest.runtime, "lua") == 0) {
        err = load_bundle(s_run_info, why, why_len);
    }
    if (err == GIII_OK) {
        err = giii_sup_launch(s_cfg.sup, &s_run_info->desc, true, &s_run_owner, why, why_len);
    }
    return err;
}

/*
 * A package went in. With Native Trust approved on the device (its own prompt, or the
 * developer session's native approval), the trust store remembers it for exactly this
 * identity (origin, publisher key, id): the native runtime then gets GIII_PERM_NATIVE.
 * A reinstall also re-enables an app the crash guard had disabled.
 */
static void on_installed(void *ctx, const giii_manifest_t *mf, bool native_ok)
{
    (void)ctx;
    native_glue_enable(mf->id);
    uint32_t asked = mf->permissions & (GIII_PERM_NATIVE | GIII_PERM_EXPERIMENTAL_API);
    if (!native_ok || asked == 0 || s_cfg.trust == NULL) {
        if (asked != 0) {
            ESP_LOGW(TAG, "Native Trust for %s not recorded (approved %d, trust store %s)", mf->id,
                     (int)native_ok, s_cfg.trust != NULL ? "yes" : "none");
        }
        return;
    }
    char why[96] = "";
    giii_identity_t who = {0};
    giii_err_t err = giii_pkgmgr_launch_info(s_pm, mf->id, s_reload_info, why, sizeof(why));
    if (err == GIII_OK) {
        err = giii_trust_identity_of(&s_reload_info->desc, &who);
    }
    if (err == GIII_OK) {
        err = giii_trust_answer(s_cfg.trust, &who, asked, asked, true);
    }
    if (err != GIII_OK) { /* the app would be refused at launch (GIII_ERR_DENIED): say why */
        ESP_LOGW(TAG, "Native Trust for %s not recorded: %s %s", mf->id, giii_err_name(err), why);
        return;
    }
    err = giii_trust_save(s_cfg.trust);
    ESP_LOGI(TAG, "Native Trust recorded for %s (origin %u, key %s)%s%s", mf->id,
             (unsigned)who.origin, who.key, err != GIII_OK ? "; not saved: " : "",
             err != GIII_OK ? giii_err_name(err) : "");
}

static bool volume_busy(void *ctx, char *why, size_t why_len)
{
    (void)ctx;
    if (s_sd_pending || sd_glue_exported()) {
        (void)snprintf(why, why_len, "the entire SD card is owned by the PC");
        return true;
    }
    return false;
}

static void devinfo(void *ctx, giii_usb_devinfo_t *d)
{
    (void)ctx;
    const giii_build_info_t *b = giii_build_info();
    (void)snprintf(d->name, sizeof(d->name), "GiiiCon");
    (void)snprintf(d->board, sizeof(d->board), "%s", giii_board_variant_name(s_cfg.board->variant));
    d->sdk = GIII_SDK_VERSION; /* the same value the package manager checks against */
    ota_glue_devinfo(d);       /* OS version, security floor, safe mode, the last update (#28) */
    ESP_LOGD(TAG, "build %s", b->build_id);
}

static size_t settings_export(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    return shell_glue_settings_export(out, cap);
}

static void on_state(void *ctx, uint8_t link, const char *op)
{
    (void)ctx;
    ESP_LOGI(TAG, "%s: %s", giii_usb_link_name(link), op); /* status bar: #22 */
}

static void log_lock(void *ctx)
{
    (void)ctx;
    taskENTER_CRITICAL(&s_log_mux);
}

static void log_unlock(void *ctx)
{
    (void)ctx;
    taskEXIT_CRITICAL(&s_log_mux);
}

/* While a companion is connected, log lines travel framed (or not at all), never raw. */
static int log_vprintf(const char *fmt, va_list ap)
{
    if (s_srv == NULL || giii_usb_server_link(s_srv) == GIII_USB_LINK_CHARGE) {
        return s_orig_vprintf(fmt, ap);
    }
    char line[200];
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    if (n > 0) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        giii_usb_server_log(s_srv, line[0], "", line, esp_timer_get_time());
    }
    return n;
}

static bool any_builtin(void *ctx, const char *rt)
{
    (void)ctx;
    return strcmp(rt, "native-builtin") == 0 || strcmp(rt, "wasm") == 0 || strcmp(rt, "lua") == 0 ||
           strcmp(rt, "native-elf") == 0;
}

/* --- import volume over mass storage (USB OTG builds) --------------------------------------- */

#define IMPORT_BASE "/import"

static giii_msc_t *s_msc;
static wl_handle_t s_import_wl = WL_INVALID_HANDLE;
static BYTE s_import_drv = 0xFF;
static FATFS *s_import_fat;
static bool s_import_mounted;
static giii_fs_t s_impfs;
static giii_import_list_t *s_imports;
static uint8_t s_import_next;
static uint32_t s_import_consent;
static bool s_import_plain_ok;
static bool s_msc_offered;
static int64_t s_host_since;

static giii_err_t imp_mount(void *ctx)
{
    (void)ctx;
    if (s_import_mounted) {
        return GIII_OK;
    }
    if (ff_diskio_get_drive(&s_import_drv) != ESP_OK ||
        ff_diskio_register_wl_partition(s_import_drv, s_import_wl) != ESP_OK) {
        return GIII_ERR_IO;
    }
    char drv[3] = {(char)('0' + s_import_drv), ':', '\0'};
    esp_vfs_fat_conf_t conf = {.base_path = IMPORT_BASE, .fat_drive = drv, .max_files = 4};
    if (esp_vfs_fat_register_cfg(&conf, &s_import_fat) != ESP_OK) {
        ff_diskio_unregister(s_import_drv);
        return GIII_ERR_IO;
    }
    FRESULT fr = f_mount(s_import_fat, drv, 1);
    if (fr != FR_OK) {
        (void)esp_vfs_fat_unregister_path(IMPORT_BASE);
        ff_diskio_unregister(s_import_drv);
        return fr == FR_NO_FILESYSTEM ? GIII_ERR_CORRUPT : GIII_ERR_IO;
    }
    s_import_mounted = true;
    return GIII_OK;
}

static giii_err_t imp_unmount(void *ctx)
{
    (void)ctx;
    if (!s_import_mounted) {
        return GIII_OK;
    }
    char drv[3] = {(char)('0' + s_import_drv), ':', '\0'};
    (void)f_mount(NULL, drv, 0); /* flushes the FAT; the wear-levelling layer stays for MSC */
    (void)esp_vfs_fat_unregister_path(IMPORT_BASE);
    ff_diskio_unregister(s_import_drv);
    s_import_mounted = false;
    return GIII_OK;
}

static giii_err_t imp_format(void *ctx)
{
    (void)ctx;
    if (ff_diskio_get_drive(&s_import_drv) != ESP_OK ||
        ff_diskio_register_wl_partition(s_import_drv, s_import_wl) != ESP_OK) {
        return GIII_ERR_IO;
    }
    char drv[3] = {(char)('0' + s_import_drv), ':', '\0'};
    void *work = heap_caps_malloc(4096, MALLOC_CAP_DEFAULT);
    MKFS_PARM opt = {.fmt = FM_ANY | FM_SFD, .au_size = 4096};
    FRESULT fr = work != NULL ? f_mkfs(drv, &opt, work, 4096) : FR_NOT_ENOUGH_CORE;
    heap_caps_free(work);
    ff_diskio_unregister(s_import_drv);
    return fr == FR_OK ? GIII_OK : GIII_ERR_IO;
}

static giii_err_t imp_quiesce(void *ctx, char *why, size_t why_len)
{
    (void)ctx;
    (void)why;
    (void)why_len;
    return GIII_OK; /* the import volume has no other users */
}

static giii_err_t imp_expose(void *ctx, bool on)
{
    (void)ctx;
    return giii_usb_esp_msc_expose(on);
}

static void import_next(void);
static void import_advance(void);

static void imp_scan(void *ctx, bool unclean)
{
    (void)ctx;
    giii_err_t err = giii_import_scan(&s_impfs, "/", unclean, s_imports);
    ESP_LOGI(TAG, "import: %s, %u ready, %u incomplete, %u corrupt", giii_err_name(err),
             s_imports->ready, s_imports->partial, s_imports->corrupt);
    s_import_next = 0;
    s_import_consent = 0;
    s_import_plain_ok = false;
    import_next();
}

static void imp_state(void *ctx, uint8_t st, const char *why)
{
    (void)ctx;
    ESP_LOGI(TAG, "usb drive: %s (%s)", giii_msc_state_name(st), why);
}

/* Walks the ready items; each one asks for exactly the consents it needs, one prompt each. */
static void import_advance(void)
{
    s_import_next++;
    s_import_consent = 0;
    s_import_plain_ok = false;
}

static void import_next(void)
{
    while (s_import_next < s_imports->count) {
        giii_import_item_t *it = &s_imports->items[s_import_next];
        if (it->status != GIII_IMPORT_READY) {
            import_advance();
            continue;
        }
        uint32_t needs = giii_import_needs(it);
        uint32_t missing = needs & ~s_import_consent;
        char subject[80];
        char detail[160];
        (void)snprintf(subject, sizeof(subject), "%s", it->id);
        (void)snprintf(detail, sizeof(detail), "%.40s %.24s (%.60s)", it->name_en, it->version,
                       it->name);
        if (missing & GIII_IMPORT_OK_UNSIGNED) {
            ui_show(PROMPT_IMPORT, GIII_USB_ASK_INSTALL_UNSIGNED, GIII_IMPORT_OK_UNSIGNED, subject,
                    detail);
            return;
        }
        if (missing & GIII_IMPORT_OK_NATIVE) {
            ui_show(PROMPT_IMPORT, GIII_USB_ASK_INSTALL_NATIVE, GIII_IMPORT_OK_NATIVE, subject,
                    detail);
            return;
        }
        if (needs == 0 && !s_import_plain_ok) { /* signed VM package: one plain confirmation */
            ui_show(PROMPT_IMPORT, GIII_USB_ASK_INSTALL, 0, subject, detail);
            return;
        }
        giii_err_t err = giii_import_apply(&s_impfs, "/", s_pm, it, s_import_consent);
        ESP_LOGI(TAG, "import %s: %s (%s)", it->name, giii_err_name(err), it->why);
        import_advance();
    }
}

static void start_msc(void)
{
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, CONFIG_GIII_USB_IMPORT_PARTITION);
    if (part == NULL || wl_mount(part, &s_import_wl) != ESP_OK) {
        ESP_LOGW(TAG, "no import partition: USB drive unavailable");
        return;
    }
    s_msc = heap_caps_malloc_prefer(sizeof(*s_msc), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    s_imports =
        heap_caps_malloc_prefer(sizeof(*s_imports), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s_msc == NULL || s_imports == NULL) {
        return;
    }
    memset(s_imports, 0, sizeof(*s_imports));
    giii_msc_ops_t ops = {.quiesce = imp_quiesce,
                          .unmount = imp_unmount,
                          .mount = imp_mount,
                          .expose = imp_expose,
                          .format = imp_format,
                          .import = imp_scan,
                          .state = imp_state};
    giii_msc_init(s_msc, &ops);
    if (imp_mount(NULL) == GIII_ERR_CORRUPT && imp_format(NULL) == GIII_OK) {
        (void)imp_mount(NULL); /* first boot: an empty FAT the PC can write to */
    }
    giii_fs_posix_init(&s_impfs, IMPORT_BASE);
    (void)giii_usb_esp_msc_attach(s_import_wl);
}

static void poll_msc(int64_t now)
{
    if (s_sd_pending) {
        bool stopped = true;
        for (uint16_t i = 1; i <= s_cfg.sup->cfg.max_apps; i++) {
            const giii_app_instance_t *a = giii_sup_app(s_cfg.sup, i);
            if (a != NULL && a->desc != NULL && !a->desc->is_shell && !sd_app_reclaimed(a))
                stopped = false;
        }
        if (stopped || now - s_sd_since > 10000000) {
            s_sd_pending = false;
            giii_err_t err = stopped ? sd_glue_drive(true) : GIII_ERR_TIMEOUT;
            if (err != GIII_OK)
                shell_glue_notify(err, "SD export stopped; the card was not given to the PC");
        }
    }
    bool sd_on = sd_glue_exported();
    if (s_msc == NULL && !sd_on) {
        return;
    }
    uint8_t ev;
    while ((ev = giii_usb_esp_msc_event()) != 0) {
        if (sd_on) {
            if (ev == GIII_MSC_HOST_EJECT || ev == GIII_MSC_HOST_GONE) {
                giii_err_t err = sd_glue_drive(false);
                if (err != GIII_OK)
                    shell_glue_notify(err, "SD could not be remounted; retry from Storage");
            }
        } else {
            giii_msc_host_event(s_msc, ev);
        }
    }
    if (sd_on)
        return; /* SD events never reach the import-volume state machine */
    if (s_msc == NULL)
        return;
    giii_msc_tick(s_msc, now);
    /* A PC without the companion: offer the USB drive once per connection. */
    bool host = giii_usb_esp_host_mounted() && !giii_usb_esp_connected();
    if (!host) {
        s_host_since = now;
        s_msc_offered = false;
        if (s_msc->state == GIII_MSC_EXPORTED) {
            giii_msc_host_event(s_msc, GIII_MSC_HOST_GONE);
        }
        return;
    }
    if (!s_msc_offered && s_msc->state == GIII_MSC_NORMAL && s_ui.src == PROMPT_NONE &&
        now - s_host_since > 3 * 1000 * 1000) {
        s_msc_offered = true;
        ui_show(PROMPT_MSC, 0, 0, "", "ファイル（.giii）をコピーしたら、PCで取り出してください");
    }
}

/* --- answers ---------------------------------------------------------------------------------- */

static void answer(bool yes)
{
    uint8_t src = s_ui.src;
    uint32_t token = s_ui.token;
    ui_hide();
    if (src == PROMPT_SERVER) {
        (void)giii_usb_answer(s_srv, token, yes);
    } else if (src == PROMPT_MSC && yes) {
        char why[96];
        if (giii_msc_start(s_msc, esp_timer_get_time(), why, sizeof(why)) != GIII_OK) {
            ESP_LOGW(TAG, "usb drive: %s", why);
        }
    } else if (src == PROMPT_IMPORT) {
        if (!yes) {
            import_advance();
        } else if (token == 0) {
            s_import_plain_ok = true;
        } else {
            s_import_consent |= token;
        }
        import_next();
    }
}

/* 0 = no button, 1 = deny, 2 = allow. Generous above and below (a finger lands a few px off
 * and nothing else on the prompt takes a touch), tight between the two. */
static int button_at(int x, int y)
{
    if (y < BTN_Y - 16 || y >= BTN_Y + BTN_H + 16) {
        return 0;
    }
    if (x >= DENY_X - 4 && x < DENY_X + BTN_W + 4) {
        return 1;
    }
    return x >= ALLOW_X - 4 && x < ALLOW_X + BTN_W + 4 ? 2 : 0;
}

void usb_glue_tap(int x0, int y0, int x1, int y1, int64_t pressed_at)
{
    if (s_ui.src == PROMPT_NONE || pressed_at < s_ui.shown_at + 500 * 1000) {
        return; /* a press that began before the prompt (or just after) is not an answer */
    }
    int b = button_at(x0, y0);
    if (b != 0 && b == button_at(x1, y1)) {
        answer(b == 2);
    }
}

void usb_glue_home(void)
{
    if (s_ui.src != PROMPT_NONE) {
        answer(false);
    }
}

/* --- lifecycle ---------------------------------------------------------------------------------
 */

void usb_glue_start(const usb_glue_config_t *cfg)
{
    s_cfg = *cfg;
    if (giii_usb_esp_start() != GIII_OK) {
        ESP_LOGW(TAG, "no USB transport in this build");
        return;
    }
    s_srv = heap_caps_malloc_prefer(sizeof(*s_srv), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    s_pm = heap_caps_malloc_prefer(sizeof(*s_pm), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    s_run_info =
        heap_caps_malloc_prefer(sizeof(*s_run_info), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    s_reload_info =
        heap_caps_malloc_prefer(sizeof(*s_reload_info), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s_srv == NULL || s_pm == NULL || s_run_info == NULL || s_reload_info == NULL ||
        cfg->pkgfs == NULL) {
        ESP_LOGE(TAG, "USB companion disabled (memory or storage)");
        return;
    }
    memset(s_pm, 0, sizeof(*s_pm));
    /* No SD driver yet: packages go to internal flash, next to the package DB. */
    if (giii_pkgmgr_init(s_pm, cfg->pkgfs, cfg->sysfs, "/data/dev.giiicon.os/pkgdb") != GIII_OK) {
        ESP_LOGE(TAG, "package manager unavailable");
        return;
    }
    s_pm->feature_query = giii_board_feature;
    s_pm->ctx = cfg->board;
    s_pm->runtime_available = any_builtin;
    (void)giii_pkgmgr_reconcile(s_pm, NULL);
    if (cfg->comp != NULL) {
        s_ui.px = heap_caps_malloc_prefer(320 * 240 * 2, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        if (s_ui.px != NULL) {
            giii_canvas_init(&s_ui.canvas, s_ui.px, 320, 240, 320);
        }
    }
    giii_usb_server_config_t sc = {.pm = s_pm,
                                   .write = tx,
                                   .confirm = on_confirm,
                                   .confirm_withdrawn = on_withdrawn,
                                   .run = on_run,
                                   .volume_busy = volume_busy,
                                   .devinfo = devinfo,
                                   .state = on_state,
                                   .installed = on_installed,
                                   .lock = log_lock,
                                   .unlock = log_unlock,
                                   .max_upload = 2u << 20, /* internal flash */
                                   /* a whole frame fits the 4 KB receive buffer several times
                                    * over: with 4 KB chunks a slow loop turn lost bytes and
                                    * uploads stalled on hardware */
                                   .max_payload = 1024};
    ota_glue_usb(&sc); /* OS updates stream into the inactive slot, not into a file */
    sc.settings_export = settings_export;
    if (giii_usb_server_init(s_srv, &sc) != GIII_OK) {
        s_srv = NULL;
        return;
    }
    s_orig_vprintf = esp_log_set_vprintf(log_vprintf);
    if (giii_usb_esp_has_msc()) {
        start_msc();
    }
}

void usb_glue_poll(int64_t now)
{
    if (s_pm != NULL) {
        run_next(now);
    }
    if (s_srv == NULL) {
        return;
    }
    uint8_t buf[512];
    size_t n;
    while ((n = giii_usb_esp_read(buf, sizeof(buf))) > 0) {
        giii_usb_server_feed(s_srv, buf, n, now);
    }
    bool conn = giii_usb_esp_connected();
    if (s_was_connected && !conn) {
        giii_usb_server_disconnect(s_srv); /* unplugged or port closed: pairing ends */
    }
    s_was_connected = conn;
    if (s_ui.deny_token != 0) {
        uint32_t t = s_ui.deny_token;
        s_ui.deny_token = 0;
        (void)giii_usb_answer(s_srv, t, false);
    }
    giii_usb_server_tick(s_srv, now);
    poll_msc(now);
}

int usb_glue_launch(const char *id, char *why, size_t why_len)
{
    if (volume_busy(NULL, why, why_len))
        return GIII_ERR_BUSY;
    return s_pm != NULL ? run_app(id, false, why, why_len) : GIII_ERR_UNAVAILABLE;
}

uint8_t usb_glue_link(void)
{
    return s_srv != NULL ? giii_usb_server_link(s_srv) : GIII_USB_LINK_CHARGE;
}

bool usb_glue_msc_busy(void)
{
    return s_sd_pending || sd_glue_exported() || (s_msc != NULL && giii_msc_busy(s_msc));
}

bool usb_glue_drive_on(void)
{
    return s_sd_pending || sd_glue_exported() ||
           (s_msc != NULL && s_msc->state == GIII_MSC_EXPORTED);
}

int usb_glue_drive(bool on)
{
    if (s_sd_pending || sd_glue_exported())
        return on ? GIII_ERR_BUSY : usb_glue_sd_drive(false);
    if (s_msc == NULL) {
        return GIII_ERR_UNSUPPORTED; /* USB-Serial/JTAG builds have no mass storage */
    }
    if (!on) {
        giii_msc_finish(s_msc);
        return GIII_OK;
    }
    char why[96];
    return giii_msc_start(s_msc, esp_timer_get_time(), why, sizeof(why));
}

bool usb_glue_sd_drive_on(void)
{
    return s_sd_pending || sd_glue_exported();
}

int usb_glue_sd_drive(bool on)
{
    if (!on) {
        if (s_sd_pending) {
            s_sd_pending = false;
            return GIII_OK;
        }
        return sd_glue_drive(false);
    }
    if (!giii_usb_esp_has_msc())
        return GIII_ERR_UNSUPPORTED;
    if (otg_glue_mode() != GIII_USB_MODE_SYNC || usb_glue_msc_busy())
        return GIII_ERR_BUSY;
    if (!sd_glue_present())
        return GIII_ERR_UNAVAILABLE;
    if (s_srv != NULL)
        giii_usb_server_disconnect(s_srv); /* abort any CDC staging writes */
    /* Stop every app before raw export: package assets, camera/recorder leases,
     * and private file handles are all reclaimed by the supervisor. */
    for (uint16_t i = 1; i <= s_cfg.sup->cfg.max_apps; i++) {
        giii_app_instance_t *a = giii_sup_app(s_cfg.sup, i);
        if (a == NULL || a->desc == NULL || a->desc->is_shell || sd_app_reclaimed(a))
            continue;
        if (a->state == GIII_APP_FAILED)
            return GIII_ERR_BUSY; /* native stop timeout retains resources until reboot */
        giii_err_t err = giii_sup_stop(s_cfg.sup, i, GIII_ERR_CANCELLED);
        if (err != GIII_OK)
            return err;
    }
    s_sd_pending = true;
    s_sd_since = esp_timer_get_time();
    return GIII_OK; /* poll waits for confirmed resource reclamation before raw export */
}
