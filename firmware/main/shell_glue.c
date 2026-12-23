#include "shell_glue.h"

#include "bus_glue.h"
#include "ext_glue.h"
#include "native_glue.h"
#include "ota_glue.h"
#include "otg_glue.h"
#include "sd_glue.h"
#include "secret_glue.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "giii/buildinfo.h"
#include "giii/gfx/image.h"
#include "giii/hal/drivers.h"
#include "giii/settings.h"
#include "giii/settings_shell.h"
#include "giii/shell/shell.h"
#include "giii/storage/path.h"
#include "giii/theme.h"
#include "store_glue.h"
#include "usb_glue.h"

static uint8_t s_open_pending; /* a screen a replacement Home asked for (#25) */
static const char *TAG = "giii.shell";

static shell_glue_config_t s_cfg;
static giii_shell_t *s_shell;
static giii_canvas_t s_canvas;
static uint16_t *s_px;
static uint16_t s_layer;
static bool s_visible;

/* Survives a software restart: "start in recovery" (Settings > Recovery). */
static RTC_NOINIT_ATTR uint32_t s_recovery_magic;
#define RECOVERY_MAGIC 0x52454356u

/* --- status ------------------------------------------------------------------------------ */

static void status(void *ctx, giii_sh_status_t *o)
{
    (void)ctx;
    memset(o, 0, sizeof(*o));
    o->battery = 255;
    if (s_cfg.power != NULL && s_cfg.power->battery.present && s_cfg.power->battery.percent >= 0) {
        o->battery = (uint8_t)s_cfg.power->battery.percent;
        o->charging = s_cfg.power->battery.charging;
        o->battery_low = o->battery < 15;
    }
    if (s_cfg.wifi != NULL) {
        o->airplane = s_cfg.wifi->airplane;
        switch (s_cfg.wifi->state) {
        case GIII_WIFI_ONLINE:
            o->wifi = 2;
            break;
        case GIII_WIFI_LIMITED:
            o->wifi = 3;
            break;
        case GIII_WIFI_SCANNING:
        case GIII_WIFI_CONNECTING:
            o->wifi = 1;
            break;
        default:
            o->wifi = 0;
        }
    }
    o->sd_present = sd_glue_present();
    o->camera_in_use = s_cfg.camera != NULL && giii_camera_in_use(s_cfg.camera);
    o->mic_in_use = s_cfg.audio != NULL && giii_audio_mic_in_use(s_cfg.audio);
    o->usb_link = usb_glue_link();
    o->usb_exposed = usb_glue_drive_on() || sd_glue_exported();
    o->usb_mode = otg_glue_mode();
    o->usb_modes = otg_glue_modes();
    o->usb_sending = otg_glue_sending();
    o->os_update = ota_glue_progress();
    giii_wall_t wall = giii_clock_wall(s_cfg.clock);
    o->wall_s = wall.source != GIII_TIME_UNKNOWN ? wall.epoch_s : 0;
    if (s_cfg.sysfs != NULL && s_cfg.sysfs->space != NULL) {
        (void)s_cfg.sysfs->space(s_cfg.sysfs->ctx, &o->free_bytes, &o->total_bytes);
    }
}

/* The picker enumerates only /media, through the SD availability/export guard. */
static giii_owner_t s_picker_owner;
static uint32_t s_picker_flags;
static void (*s_picker_done)(void *, int, giii_handle_t);
static void *s_picker_ctx;
static bool s_picker_suspended;
static uint32_t s_picker_launches;
static giii_owner_t s_picker_resume;

typedef struct {
    const giii_fs_t *fs;
    uint32_t target, seen;
    giii_sh_file_t *out;
    char relative[192];
    uint8_t depth;
    bool found;
    int err;
} picker_scan_t;

static int picker_list(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    (void)size;
    picker_scan_t *p = ctx;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return 0;
    char relative[192];
    int n = snprintf(relative, sizeof(relative), "%s%s%s", p->relative, p->relative[0] ? "/" : "",
                     name);
    if (n < 0 || (size_t)n >= sizeof(relative) || giii_path_check_relative(relative) != GIII_OK)
        return 0;
    if (is_dir) {
        if (p->depth >= 8)
            return 0;
        char path[200];
        snprintf(path, sizeof(path), "/media/%s", relative);
        picker_scan_t child = *p;
        snprintf(child.relative, sizeof(child.relative), "%s", relative);
        child.depth++;
        int err = p->fs->list(p->fs->ctx, path, picker_list, &child);
        p->seen = child.seen;
        p->found = child.found;
        if (err != GIII_OK)
            p->err = err;
        if (child.err != GIII_OK)
            p->err = child.err;
        return p->found || p->err != GIII_OK;
    }
    if (p->seen++ != p->target)
        return 0;
    snprintf(p->out->path, sizeof(p->out->path), "%s", relative);
    snprintf(p->out->name, sizeof(p->out->name), "%s", name);
    p->found = true;
    return 1;
}

static int file_item(void *ctx, uint32_t i, giii_sh_file_t *out)
{
    (void)ctx;
    const giii_fs_t *fs = sd_glue_fs();
    if (!sd_glue_present() || fs == NULL)
        return GIII_ERR_UNAVAILABLE;
    picker_scan_t scan = {.fs = fs, .target = i, .out = out};
    int err = fs->list(fs->ctx, "/media", picker_list, &scan);
    if (err != GIII_OK)
        return err;
    if (scan.err != GIII_OK)
        return scan.err;
    return scan.found ? GIII_OK : GIII_ERR_NOT_FOUND;
}

static int file_chosen(void *ctx, const char *path)
{
    (void)ctx;
    if (s_picker_done == NULL)
        return GIII_OK; /* owner browsing Settings, no grant */
    giii_app_instance_t *app = giii_sup_app(s_cfg.sup, s_picker_owner);
    if (app == NULL || app->launches != s_picker_launches || app->state >= GIII_APP_STOPPING) {
        s_picker_done = NULL;
        s_picker_owner = GIII_OWNER_NONE;
        return GIII_ERR_NOT_FOUND;
    }
    giii_handle_t handle = 0;
    int err = path == NULL ? GIII_ERR_AGAIN
              : s_cfg.media_storage != NULL
                  ? giii_storage_grant_media(s_cfg.media_storage, s_picker_owner, path,
                                             s_picker_flags, &handle)
                  : GIII_ERR_UNAVAILABLE;
    if (path != NULL && err != GIII_OK)
        return err; /* keep selection open to retry */
    void (*done)(void *, int, giii_handle_t) = s_picker_done;
    void *done_ctx = s_picker_ctx;
    giii_owner_t owner = s_picker_owner;
    bool resume = s_picker_suspended;
    s_picker_done = NULL;
    s_picker_owner = GIII_OWNER_NONE;
    s_picker_suspended = false;
    if (resume) {
        if (app->state == GIII_APP_SUSPENDED)
            (void)giii_sup_resume(s_cfg.sup, owner, true);
        else
            s_picker_resume = owner; /* await asynchronous SUSPEND acknowledgement */
    }
    done(done_ctx, err, handle);
    return GIII_OK;
}

int shell_glue_pick(giii_owner_t owner, uint32_t flags, void (*done)(void *, int, giii_handle_t),
                    void *ctx)
{
    if (s_shell == NULL || done == NULL || owner == GIII_OWNER_OS || owner == GIII_OWNER_NONE)
        return GIII_ERR_INVALID_ARG;
    if (s_picker_done != NULL || s_picker_resume != GIII_OWNER_NONE)
        return GIII_ERR_BUSY;
    if (flags != GIII_FS_READ && flags != (GIII_FS_READ | GIII_FS_WRITE))
        return GIII_ERR_DENIED;
    giii_app_instance_t *app = giii_sup_app(s_cfg.sup, owner);
    if (app == NULL)
        return GIII_ERR_NOT_FOUND;
    giii_sup_diag_t diag;
    giii_sup_diag(s_cfg.sup, &diag);
    if (diag.foreground != owner)
        return GIII_ERR_DENIED;
    int err = giii_sup_suspend(s_cfg.sup, owner);
    if (err != GIII_OK)
        return err;
    s_picker_owner = owner;
    s_picker_launches = app->launches;
    s_picker_flags = flags;
    s_picker_done = done;
    s_picker_ctx = ctx;
    s_picker_suspended = true;
    s_visible = true;
    (void)giii_comp_show(s_cfg.comp, GIII_OWNER_OS, s_layer, true);
    giii_shell_pick(s_shell);
    return GIII_OK;
}

/* Credentials stay in the Wi-Fi manager and OS save, never shell.prefs. */
static int wifi_scan(void *ctx)
{
    (void)ctx;
    return s_cfg.wifi != NULL ? giii_wifi_scan(s_cfg.wifi, esp_timer_get_time())
                              : GIII_ERR_UNAVAILABLE;
}

static int wifi_scan_item(void *ctx, uint16_t index, giii_shell_wifi_ap_t *out)
{
    (void)ctx;
    if (out == NULL)
        return GIII_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (s_cfg.wifi == NULL)
        return GIII_ERR_UNAVAILABLE;
    giii_wifi_ap_t ap;
    giii_err_t err = giii_wifi_scan_item(s_cfg.wifi, index, &ap);
    if (err != GIII_OK)
        return err;
    memcpy(out->ssid, ap.ssid, sizeof(out->ssid));
    out->rssi = ap.rssi;
    out->open = ap.open;
    return GIII_OK;
}

static int wifi_join(void *ctx, const char *ssid, const char *password)
{
    (void)ctx;
    if (ssid == NULL)
        return GIII_ERR_INVALID_ARG;
    if (s_cfg.wifi == NULL)
        return GIII_ERR_UNAVAILABLE;
    bool hidden = true;
    for (uint8_t i = 0; i < s_cfg.wifi->nseen; i++) {
        if (strcmp(ssid, s_cfg.wifi->seen[i].ssid) == 0)
            hidden = false;
    }
    int err = giii_wifi_add(s_cfg.wifi, ssid, password, 0, hidden);
    if (err != GIII_OK)
        return err;
    err = secret_glue_wifi_save(s_cfg.wifi);
    if (err != GIII_OK)
        return err;
    return giii_wifi_connect_saved(s_cfg.wifi, ssid, esp_timer_get_time());
}

static void text_session(void *ctx, bool active, bool secret)
{
    (void)ctx;
    if (s_cfg.input == NULL)
        return;
    if (active)
        (void)giii_input_text_begin(s_cfg.input, GIII_OWNER_OS, secret);
    else
        giii_input_text_end(s_cfg.input, GIII_OWNER_OS);
}

#if CONFIG_GIII_PROFILE_HARDWARE_TEST
static const char *const s_hw_features[] = {
    "display",      "touch", "camera",    "speaker", "microphone", "imu.accel", "imu.gyro",
    "magnetometer", "light", "proximity", "rtc",     "battery",    "sd",        "usb.device",
    "usb.host",     "wifi",  "ble",       "port.a",  "ioexp"};
static char s_hw_result[sizeof(s_hw_features) / sizeof(s_hw_features[0])][64];

static int hardware_check(void *ctx, uint32_t i)
{
    (void)ctx;
    if (i >= sizeof(s_hw_features) / sizeof(s_hw_features[0]))
        return GIII_ERR_INVALID_ARG;
    if (s_cfg.board == NULL || !s_cfg.board->probed)
        return GIII_ERR_UNAVAILABLE;
    char *result = s_hw_result[i];
    int err = GIII_OK;
    if (i == 12) { /* SD: explicit retry mounts, never formats or repairs the medium. */
        err = sd_glue_retry();
        snprintf(result, 64, "mount %s; %s", err == GIII_OK ? "ready" : "unavailable",
                 sd_glue_readonly() ? "read-only" : "read/write");
    } else if (i == 1) {
        giii_touch_point_t points[2];
        int n = giii_ft6336_read(&s_cfg.board->dev[GIII_HW_TOUCH], points, 2);
        err = n < 0 ? n : GIII_OK;
        if (n > 0)
            snprintf(result, 64, "%d touches; x=%u y=%u", n, points[0].x, points[0].y);
        else
            snprintf(result, 64, "%s; touch again to sample",
                     n == 0 ? "no contact" : "read failed");
    } else if (i == 10) {
        giii_rtc_time_t time;
        bool valid = false;
        err = giii_bm8563_get(&s_cfg.board->dev[GIII_HW_RTC], &time, &valid);
        if (err == GIII_OK)
            snprintf(result, 64, "%02u:%02u:%02u; %s", time.hour, time.minute, time.second,
                     valid ? "clock valid" : "clock degraded");
        else
            snprintf(result, 64, "clock unavailable");
    } else if (i == 11) {
        giii_power_status_t power;
        err = giii_axp2101_status(&s_cfg.board->dev[GIII_HW_PMIC], &power);
        if (err == GIII_OK)
            snprintf(result, 64, "battery %d%% %umV; VBUS %umV", power.percent, power.vbat_mv,
                     power.vbus_mv);
        else
            snprintf(result, 64, "PMIC read unavailable");
    } else if (i == 18) {
        uint8_t p0, p1;
        err = giii_aw9523_get_inputs(&s_cfg.board->dev[GIII_HW_IOEXP], &p0, &p1);
        if (err == GIII_OK)
            snprintf(result, 64, "inputs P0=%02x P1=%02x", p0, p1);
        else
            snprintf(result, 64, "IO expander unavailable");
    } else {
        static const int hw[] = {
            -1, GIII_HW_TOUCH, GIII_HW_CAMERA, GIII_HW_AMP, GIII_HW_ADC, GIII_HW_IMU, GIII_HW_IMU,
            -1, GIII_HW_LIGHT, GIII_HW_LIGHT};
        if (i < sizeof(hw) / sizeof(hw[0]) && hw[i] >= 0) {
            /* ACK only: do not reset a running sensor, change its bank or capture media. */
            giii_i2c_dev_t dev = s_cfg.board->dev[hw[i]];
            dev.status = GIII_DEV_UNPROBED;
            dev.consecutive_failures = 0;
            err = giii_i2c_xfer(&dev, NULL, 0, NULL, 0);
            snprintf(result, 64, "%s; function/accuracy not verified",
                     err == GIII_OK ? "ACK" : "no ACK");
        } else {
            giii_feature_status_t st = giii_board_feature(s_cfg.board, s_hw_features[i]);
            err = st == GIII_FEATURE_SUPPORTED ? GIII_OK : GIII_ERR_UNAVAILABLE;
            snprintf(result, 64, "%s; function/accuracy not verified",
                     st == GIII_FEATURE_SUPPORTED ? "capability reported" : "unavailable");
        }
    }
    return err;
}

static bool hardware_item(void *ctx, uint32_t i, char name[48], char state[64])
{
    (void)ctx;
    if (i >= sizeof(s_hw_features) / sizeof(s_hw_features[0]))
        return false;
    snprintf(name, 48, "%s", s_hw_features[i]);
    if (s_hw_result[i][0]) {
        snprintf(state, 64, "%s", s_hw_result[i]);
        return true;
    }
    giii_feature_status_t st = s_cfg.board != NULL
                                   ? giii_board_feature(s_cfg.board, s_hw_features[i])
                                   : GIII_FEATURE_UNAVAILABLE;
    if (i == 12)
        st = sd_glue_present() ? GIII_FEATURE_SUPPORTED : GIII_FEATURE_UNAVAILABLE;
    snprintf(state, 64, "%s (not hardware verified)",
             st == GIII_FEATURE_UNSUPPORTED   ? "unsupported"
             : st == GIII_FEATURE_UNAVAILABLE ? "unavailable"
                                              : "reported available");
    return true;
}
#endif

/* --- packages -------------------------------------------------------------------------------- */

static uint8_t trust_of(const giii_pkgrec_t *r, const giii_manifest_t *m)
{
    if (strcmp(m->runtime, "native-elf") == 0 || m->type == GIII_PKG_EXTENSION) {
        return GIII_TRUST_NATIVE;
    }
    switch (r->origin) {
    case GIII_ORIGIN_OFFICIAL:
        return GIII_TRUST_OFFICIAL;
    case GIII_ORIGIN_SIGNED_USB:
        return GIII_TRUST_SIGNED;
    default:
        return GIII_TRUST_UNSIGNED;
    }
}

/* Version a is newer than b (semver; unreadable versions are never newer). */
static bool newer(const char *a, const char *b)
{
    giii_semver_t va, vb;
    return giii_semver_parse(a, &va) == GIII_OK && giii_semver_parse(b, &vb) == GIII_OK &&
           giii_semver_cmp(&va, &vb) > 0;
}

static bool installed(void *ctx, uint32_t i, giii_sh_pkg_t *o)
{
    (void)ctx;
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    if (pm == NULL || pm->db == NULL) {
        return false;
    }
    uint32_t seen = 0;
    for (uint32_t k = 0; k < GIII_PKGDB_MAX; k++) {
        const giii_pkgrec_t *r = &pm->db->recs[k];
        if (!r->used || seen++ != i) {
            continue;
        }
        memset(o, 0, sizeof(*o));
        (void)snprintf(o->id, sizeof(o->id), "%s", r->id);
        (void)snprintf(o->version, sizeof(o->version), "%s", r->version);
        o->type = r->type;
        o->installed = true;
        giii_manifest_t *m =
            heap_caps_malloc_prefer(sizeof(*m), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        if (m != NULL && giii_pkgmgr_manifest(pm, r->id, m) == GIII_OK) {
            (void)snprintf(o->name, sizeof(o->name), "%s", m->name_en[0] ? m->name_en : r->id);
            o->permissions = m->permissions;
            o->trust = trust_of(r, m);
            o->crashed = o->trust == GIII_TRUST_NATIVE && native_glue_disabled(r->id);
            for (uint8_t f = 0; f < m->required_count && f < 4; f++) {
                (void)snprintf(o->features[f], sizeof(o->features[f]), "%.23s", m->required[f]);
                o->nfeatures++;
            }
        } else {
            (void)snprintf(o->name, sizeof(o->name), "%s", r->id);
        }
        heap_caps_free(m);
        giii_idx_entry_t *e =
            heap_caps_malloc_prefer(sizeof(*e), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        for (uint32_t c = 0; e != NULL && store_glue_catalog(c, e) == GIII_OK; c++) {
            if (strcmp(e->id, r->id) == 0 && strcmp(e->key, r->key) != 0 && !e->revoked) {
                o->other_publisher = true; /* the library's copy is another author's */
            } else if (strcmp(e->id, r->id) == 0 && newer(e->version, r->version) && !e->revoked) {
                o->update_available = true;
            }
            if (strcmp(e->id, r->id) == 0 && strcmp(e->version, r->version) == 0) {
                o->reviewed = e->reviewed;
                o->revoked = e->revoked;
            }
        }
        heap_caps_free(e);
        return true;
    }
    return false;
}

static int catalog(void *ctx, uint32_t i, giii_sh_pkg_t *o)
{
    (void)ctx;
    giii_idx_entry_t *e =
        heap_caps_malloc_prefer(sizeof(*e), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    int err = e != NULL ? store_glue_catalog(i, e) : GIII_ERR_NO_MEM;
    if (err == GIII_OK) {
        memset(o, 0, sizeof(*o));
        (void)snprintf(o->id, sizeof(o->id), "%s", e->id);
        (void)snprintf(o->name, sizeof(o->name), "%s", e->name[0] ? e->name : e->id);
        (void)snprintf(o->version, sizeof(o->version), "%s", e->version);
        o->type = e->type;
        o->trust = strcmp(e->runtime, "native-elf") == 0 ? GIII_TRUST_NATIVE : GIII_TRUST_OFFICIAL;
        o->reviewed = e->reviewed;
        o->revoked = e->revoked;
        o->size = e->length;
        giii_pkgmgr_t *pm = usb_glue_pkgmgr();
        const giii_pkgrec_t *r = pm != NULL ? giii_pkgmgr_find(pm, e->id) : NULL;
        o->installed = r != NULL;
        o->other_publisher = r != NULL && strcmp(r->key, e->key) != 0;
        o->update_available = r != NULL && !o->other_publisher && newer(e->version, r->version);
    }
    heap_caps_free(e);
    return err;
}

static bool pkg_about(void *ctx, const char *id, uint8_t lang, char *out, size_t cap)
{
    (void)ctx;
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    if (pm != NULL && giii_pkgmgr_find(pm, id) != NULL) {
        giii_manifest_t *m =
            heap_caps_malloc_prefer(sizeof(*m), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        bool ok = m != NULL && giii_pkgmgr_manifest(pm, id, m) == GIII_OK;
        if (ok) {
            const char *d = lang == GIII_LANG_JA && m->description_ja[0] ? m->description_ja
                                                                         : m->description_en;
            (void)snprintf(out, cap, "%s", d);
        }
        heap_caps_free(m);
        return ok && out[0] != '\0';
    }
    giii_idx_entry_t *e =
        heap_caps_malloc_prefer(sizeof(*e), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    bool found = false;
    for (uint32_t c = 0; e != NULL && !found && store_glue_catalog(c, e) == GIII_OK; c++) {
        if (strcmp(e->id, id) == 0) {
            (void)snprintf(out, cap, "%s", e->summary); /* the index carries English only */
            found = out[0] != '\0';
        }
    }
    heap_caps_free(e);
    return found;
}

static int get(void *ctx, const char *id)
{
    (void)ctx;
    return store_glue_request_install(id, false);
}

static int get_replace(void *ctx, const char *id)
{
    (void)ctx;
    return store_glue_request_install(id, true);
}

static int launch(void *ctx, const char *id)
{
    (void)ctx;
    char why[128] = "";
    int err = usb_glue_launch(id, why, sizeof(why));
    if (err != GIII_OK) {
        ESP_LOGW(TAG, "launch %s: %s (%s)", id, giii_err_name(err), why);
    }
    return err;
}

/* The trust record of an installed package (its exact identity). */
static bool identity_of(const char *id, giii_identity_t *who)
{
    /* a few KB: neither static RAM nor the OS task's stack */
    giii_launch_info_t *li =
        heap_caps_malloc_prefer(sizeof(*li), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    char why[96];
    bool ok = li != NULL && pm != NULL &&
              giii_pkgmgr_launch_info(pm, id, li, why, sizeof(why)) == GIII_OK &&
              giii_trust_identity_of(&li->desc, who) == GIII_OK;
    heap_caps_free(li);
    return ok;
}

static int uninstall(void *ctx, const char *id, bool keep_saves)
{
    (void)ctx;
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    giii_identity_t who;
    bool known = s_cfg.trust != NULL && identity_of(id, &who);
    char why[128];
    int err = pm != NULL ? giii_pkgmgr_uninstall(pm, id, keep_saves, why, sizeof(why))
                         : GIII_ERR_UNAVAILABLE;
    if (err == GIII_OK && known && giii_trust_forget(s_cfg.trust, &who) == GIII_OK) {
        (void)giii_trust_save(s_cfg.trust); /* removing an app withdraws its Native Trust too */
    }
    return err;
}

/* Native Trust for a catalog package, for the identity it will be installed under. */
static int native_consent(void *ctx, const char *id)
{
    (void)ctx;
    if (s_cfg.trust == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    giii_idx_entry_t *e =
        heap_caps_malloc_prefer(sizeof(*e), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    int err = e != NULL ? GIII_ERR_NOT_FOUND : GIII_ERR_NO_MEM;
    for (uint32_t i = 0;
         e != NULL && err == GIII_ERR_NOT_FOUND && store_glue_catalog(i, e) == GIII_OK; i++) {
        if (strcmp(e->id, id) != 0) {
            continue;
        }
        giii_identity_t who;
        uint32_t asked = GIII_PERM_NATIVE | GIII_PERM_EXPERIMENTAL_API;
        err = giii_identity_make(&who, GIII_ORIGIN_OFFICIAL, e->key, e->id);
        if (err == GIII_OK) {
            err = giii_trust_answer(s_cfg.trust, &who, asked, asked, true);
        }
        if (err == GIII_OK) {
            (void)giii_trust_save(s_cfg.trust);
        }
    }
    heap_caps_free(e);
    return err;
}

static int apply_theme(void *ctx, const char *id)
{
    (void)ctx;
    ESP_LOGI(TAG, "theme: %s", id[0] ? id : "built-in"); /* committed; the shell saves it */
    return GIII_OK;
}

/* --- themes (#23): data from the package, nothing runs ------------------------------------- */

static giii_theme_loaded_t *s_theme; /* heap (PSRAM): the theme on screen */
static bool s_theme_loaded;
/* UI sounds play straight from the theme's buffers: stop them before those are freed */
static giii_voice_id_t s_ui_voices[GIII_MIX_MAX_VOICES];
static uint8_t s_ui_voice_next;
static const giii_pkgrec_t *s_theme_rec;

static giii_err_t read_file(giii_pkgmgr_t *pm, const char *path, size_t max, uint8_t **data,
                            size_t *len)
{
    int fd = pm->fs->open(pm->fs->ctx, path, GIII_FS_READ);
    if (fd < 0) {
        return GIII_ERR_NOT_FOUND;
    }
    uint8_t *buf = heap_caps_malloc_prefer(max + 1, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    long n = buf != NULL ? pm->fs->read(pm->fs->ctx, fd, buf, max + 1) : -1;
    (void)pm->fs->close(pm->fs->ctx, fd);
    if (n < 0 || (size_t)n > max) {
        heap_caps_free(buf);
        return n < 0 ? GIII_ERR_IO : GIII_ERR_NO_SPACE;
    }
    *data = buf;
    *len = (size_t)n;
    return GIII_OK;
}

/* A theme file: inside the theme package, or "asset:<id>/<path>" in an asset package the
 * theme depends on (the package manager verified both when they were installed). */
static giii_err_t theme_read(void *ctx, const char *path, size_t max, uint8_t **data, size_t *len)
{
    (void)ctx;
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    const giii_pkgrec_t *r = s_theme_rec;
    if (pm == NULL || r == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    char full[256];
    if (strncmp(path, "asset:", 6) == 0) {
        char id[65];
        const char *slash = strchr(path + 6, '/');
        size_t n = slash != NULL ? (size_t)(slash - (path + 6)) : 0;
        if (n == 0 || n >= sizeof(id)) {
            return GIII_ERR_INVALID_ARG;
        }
        memcpy(id, path + 6, n);
        id[n] = '\0';
        bool listed = false;
        for (uint8_t i = 0; i < r->dep_count; i++) {
            listed = listed || strcmp(r->deps[i], id) == 0;
        }
        const giii_pkgrec_t *a = listed ? giii_pkgmgr_find(pm, id) : NULL;
        if (a == NULL || a->type != GIII_PKG_ASSET) {
            return GIII_ERR_NOT_FOUND; /* only declared, installed asset packages */
        }
        (void)snprintf(full, sizeof(full), "/packages/%s/%s/%s", a->id, a->dir, slash + 1);
    } else {
        (void)snprintf(full, sizeof(full), "/packages/%s/%s/%s", r->id, r->dir, path);
    }
    return read_file(pm, full, max, data, len);
}

static int usb_mode(void *ctx, uint8_t mode)
{
    (void)ctx;
    return otg_glue_request(mode);
}

static void *theme_alloc(size_t bytes)
{
    return heap_caps_malloc_prefer(bytes, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
}

static int theme_style(void *ctx, const char *id, giii_shell_style_t *out, char *why,
                       size_t why_len)
{
    (void)ctx;
    if (s_theme_loaded) {
        for (size_t i = 0; s_cfg.audio != NULL && i < GIII_MIX_MAX_VOICES; i++) {
            if (s_ui_voices[i] != 0) {
                /* no fade: the mixer lets go of the samples before this returns */
                (void)giii_audio_voice_stop(s_cfg.audio, GIII_OWNER_OS, s_ui_voices[i], 0);
                s_ui_voices[i] = 0;
            }
        }
        giii_theme_free(s_theme);
        s_theme_loaded = false;
    }
    giii_shell_default_style(out);
    if (id[0] == '\0') {
        return GIII_OK;
    }
    if (s_cfg.safe_mode) {
        return GIII_ERR_UNAVAILABLE; /* safe mode (#28): the built-in look, the choice kept */
    }
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    s_theme_rec = pm != NULL ? giii_pkgmgr_find(pm, id) : NULL;
    if (s_theme_rec == NULL || s_theme_rec->type != GIII_PKG_THEME || s_theme == NULL) {
        (void)snprintf(why, why_len, "not an installed theme");
        return GIII_ERR_NOT_FOUND;
    }
    uint8_t *json = NULL;
    size_t len = 0;
    char path[200];
    (void)snprintf(path, sizeof(path), "/packages/%s/%s/theme.json", s_theme_rec->id,
                   s_theme_rec->dir);
    giii_err_t e = read_file(pm, path, GIII_THEME_JSON_MAX, &json, &len);
    if (e != GIII_OK) {
        (void)snprintf(why, why_len, "theme.json is missing");
        return GIII_ERR_CORRUPT;
    }
    giii_theme_files_t files = {theme_read, NULL, theme_alloc};
    e = giii_theme_load(s_theme, (const char *)json, len, &files, why, why_len);
    heap_caps_free(json);
    if (e != GIII_OK) {
        ESP_LOGW(TAG, "theme %s refused: %s", id, why);
        return e;
    }
    s_theme_loaded = true;
    for (uint8_t i = 0; i < s_theme->warn.n; i++) {
        ESP_LOGW(TAG, "theme %s: %s", id, s_theme->warn.msg[i]);
    }
    giii_theme_style(s_theme, out);
    return GIII_OK;
}

/* --- package icons -------------------------------------------------------------------------- */

/* Decoded Home tile images, by package id and install directory (an update, a rollback or a
 * reinstall each has its own). Only what is on screen is asked for, so a few slots are
 * enough; a package without one costs no pixels. */
#define ICON_SLOTS 16
typedef struct {
    char id[65];
    char dir[16];
    uint16_t *px; /* NULL: none, or not usable */
    int16_t w, h;
    uint32_t used;
} icon_slot_t;
static icon_slot_t *s_icons; /* heap (PSRAM) */
static uint32_t s_icon_tick;

static void icon_load(giii_pkgmgr_t *pm, const giii_pkgrec_t *r, icon_slot_t *slot)
{
    giii_manifest_t *m =
        heap_caps_malloc_prefer(sizeof(*m), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    uint8_t *data = NULL;
    size_t len = 0;
    char path[256], why[96] = "";
    giii_err_t e = m != NULL ? giii_pkgmgr_manifest(pm, r->id, m) : GIII_ERR_NO_MEM;
    if (e == GIII_OK && m->icon[0] == '\0') {
        heap_caps_free(m);
        return; /* the colour and first letter */
    }
    if (e == GIII_OK) {
        (void)snprintf(path, sizeof(path), "/packages/%s/%s/%s", r->id, r->dir, m->icon);
        e = read_file(pm, path,
                      (size_t)GIII_MANIFEST_ICON_MAX * GIII_MANIFEST_ICON_MAX * 4u + 1024u, &data,
                      &len);
    }
    heap_caps_free(m);
    int16_t w = 0, h = 0;
    if (e == GIII_OK) {
        e = giii_bmp_size(data, len, &w, &h, why, sizeof(why));
    }
    if (e == GIII_OK && (w > GIII_MANIFEST_ICON_MAX || h > GIII_MANIFEST_ICON_MAX)) {
        (void)snprintf(why, sizeof(why), "%dx%d is over %dx%d", w, h, GIII_MANIFEST_ICON_MAX,
                       GIII_MANIFEST_ICON_MAX);
        e = GIII_ERR_NO_SPACE;
    }
    uint16_t *px = NULL;
    if (e == GIII_OK) {
        size_t n = (size_t)w * (size_t)h;
        px = theme_alloc(n * 2u);
        e = px != NULL ? giii_bmp_decode(data, len, px, n, &w, &h, why, sizeof(why))
                       : GIII_ERR_NO_MEM;
    }
    heap_caps_free(data);
    if (e != GIII_OK) {
        heap_caps_free(px);
        ESP_LOGW(TAG, "icon of %s: %s %s", r->id, giii_err_name(e), why);
        return;
    }
    slot->px = px;
    slot->w = w;
    slot->h = h;
}

static bool pkg_icon(void *ctx, const char *id, giii_shell_image_t *out)
{
    (void)ctx;
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    const giii_pkgrec_t *r = pm != NULL ? giii_pkgmgr_find(pm, id) : NULL;
    if (r == NULL) {
        return false;
    }
    if (s_icons == NULL) {
        s_icons = heap_caps_calloc_prefer(ICON_SLOTS, sizeof(*s_icons), 2, MALLOC_CAP_SPIRAM,
                                          MALLOC_CAP_INTERNAL);
        if (s_icons == NULL) {
            return false;
        }
    }
    icon_slot_t *slot = NULL, *victim = &s_icons[0];
    for (int i = 0; i < ICON_SLOTS && slot == NULL; i++) {
        icon_slot_t *t = &s_icons[i];
        if (strcmp(t->id, id) == 0) {
            if (strcmp(t->dir, r->dir) == 0) {
                slot = t;
            } else {
                victim = t; /* another install of it: replace that one */
                victim->used = 0;
            }
        } else if (t->used < victim->used) {
            victim = t;
        }
    }
    if (slot == NULL) {
        /* the pixels handed out last time are not in use any more (see giii_shell_ops_t) */
        heap_caps_free(victim->px);
        memset(victim, 0, sizeof(*victim));
        (void)snprintf(victim->id, sizeof(victim->id), "%s", r->id);
        (void)snprintf(victim->dir, sizeof(victim->dir), "%s", r->dir);
        icon_load(pm, r, victim);
        slot = victim;
    }
    slot->used = ++s_icon_tick;
    if (slot->px == NULL) {
        return false;
    }
    *out = (giii_shell_image_t){slot->px, slot->w, slot->h};
    return true;
}

static void ui_sound(void *ctx, uint8_t which)
{
    (void)ctx;
    if (s_cfg.audio == NULL || !s_theme_loaded || which >= GIII_UI_SOUNDS ||
        s_theme->sound_data[which] == NULL) {
        return;
    }
    const giii_wav_t *w = &s_theme->sound[which];
    giii_voice_id_t v;
    if (giii_audio_play_sample(s_cfg.audio, GIII_OWNER_OS, GIII_AUDIO_UI, w->pcm, w->frames,
                               w->rate, w->channels, false, &v) == GIII_OK) {
        s_ui_voices[s_ui_voice_next] = v;
        s_ui_voice_next = (uint8_t)((s_ui_voice_next + 1) % GIII_MIX_MAX_VOICES);
    }
}

static int delete_saves(void *ctx, const char *id)
{
    (void)ctx;
    char path[160];
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    if (pm == NULL || giii_path_build(GIII_AREA_DATA, id, NULL, path, sizeof(path)) != GIII_OK) {
        return GIII_ERR_INVALID_ARG;
    }
    return giii_fs_rmtree(pm->fs, path);
}

static bool app_perms(void *ctx, uint32_t i, giii_sh_app_perms_t *o)
{
    (void)ctx;
    uint32_t seen = 0;
    for (uint16_t k = 0; k < s_cfg.sup->cfg.max_apps; k++) {
        giii_app_instance_t *a = &s_cfg.sup->apps[k];
        bool live = a->used && a->state != GIII_APP_STOPPED && a->state != GIII_APP_FAILED &&
                    a->state != GIII_APP_INSTALLED;
        if (!live || a->desc == NULL || seen++ != i) {
            continue;
        }
        memset(o, 0, sizeof(*o));
        (void)snprintf(o->app, sizeof(o->app), "%s", a->desc->id);
        o->perms = a->perms_granted & ~(uint32_t)GIII_PERM_SYSTEM;
        o->background = a->state == GIII_APP_BACKGROUND;
        o->running = true;
        return true;
    }
    return false;
}

static giii_owner_t owner_of(const char *app)
{
    for (uint16_t k = 0; k < s_cfg.sup->cfg.max_apps; k++) {
        giii_app_instance_t *a = &s_cfg.sup->apps[k];
        if (a->used && a->desc != NULL && strcmp(a->desc->id, app) == 0) {
            return a->id;
        }
    }
    return GIII_OWNER_NONE;
}

static int revoke(void *ctx, const char *app, uint32_t perms)
{
    (void)ctx;
    giii_owner_t o = owner_of(app);
    return o != GIII_OWNER_NONE ? giii_sup_revoke(s_cfg.sup, o, perms) : GIII_ERR_NOT_FOUND;
}

static int stop_app(void *ctx, const char *app)
{
    (void)ctx;
    giii_owner_t o = owner_of(app);
    return o != GIII_OWNER_NONE ? giii_sup_stop(s_cfg.sup, o, GIII_OK) : GIII_ERR_NOT_FOUND;
}

static void set_volume(void *ctx, uint8_t percent)
{
    (void)ctx;
    if (s_cfg.audio != NULL) {
        giii_audio_volume(s_cfg.audio, (int32_t)percent * 32767 / 100);
    }
}

static void set_brightness(void *ctx, uint8_t percent)
{
    (void)ctx;
    (void)giii_axp2101_backlight(&s_cfg.board->dev[GIII_HW_PMIC], (uint8_t)(percent * 255 / 100));
}

static void set_airplane(void *ctx, bool on)
{
    (void)ctx;
    if (s_cfg.wifi != NULL) {
        giii_wifi_airplane(s_cfg.wifi, on, esp_timer_get_time());
    }
}

static int usb_drive(void *ctx, bool on)
{
    (void)ctx;
    return usb_glue_drive(on);
}

static int sd_drive(void *ctx, bool on)
{
    (void)ctx;
    return usb_glue_sd_drive(on);
}

static bool sd_exported(void *ctx)
{
    (void)ctx;
    return usb_glue_sd_drive_on();
}

static int native_enable(void *ctx, const char *id)
{
    (void)ctx;
    native_glue_enable(id);
    return GIII_OK;
}

static int sd_format(void *ctx)
{
    (void)ctx;
    return sd_glue_format();
}

static size_t diagnostics(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    const giii_build_info_t *b = giii_build_info();
    giii_sup_diag_t d;
    giii_sup_diag(s_cfg.sup, &d);
    int n = snprintf(out, cap, "%s %s\nfree internal %u, PSRAM %u\nhandles %u, apps memory %u",
                     b->build_id, b->board, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)d.handles_used,
                     (unsigned)d.mem_committed);
    return n > 0 ? (size_t)n : 0;
}

static int export_diagnostics(void *ctx)
{
    char text[200];
    size_t n = diagnostics(ctx, text, sizeof(text));
    /* reaches the PC as LOG frames while `giii usb logs` runs, or on the console */
    ESP_LOGI(TAG, "diagnostics: %.*s", (int)n, text);
    return GIII_OK;
}

static int factory_reset(void *ctx, bool keep_saves)
{
    (void)ctx;
    if (usb_glue_drive_on() || usb_glue_msc_busy())
        return GIII_ERR_BUSY;
    ESP_LOGW(TAG, "reset (%s saves)", keep_saves ? "keep" : "erase");
    int secret_err = secret_glue_clear();
    if (secret_err != GIII_OK)
        return secret_err;
    if (s_cfg.sysfs != NULL) {
        (void)giii_fs_rmtree(s_cfg.sysfs, "/data/dev.giiicon.os/.saves");
        if (!keep_saves) {
            giii_pkgmgr_t *pm = usb_glue_pkgmgr();
            const giii_pkgdb_t *db = pm != NULL ? pm->db : NULL;
            for (uint32_t k = 0; db != NULL && k < GIII_PKGDB_MAX; k++) {
                if (db->recs[k].used) {
                    char why[96];
                    (void)giii_pkgmgr_uninstall(pm, db->recs[k].id, false, why, sizeof(why));
                }
            }
        }
    }
    /* Clear RAM credentials and provision any repaired secret namespace only
     * on the next boot, before RF/ADC start. No stale directory or key survives. */
    esp_restart();
    return GIII_OK;
}

bool shell_glue_recovery_requested(void)
{
    return s_recovery_magic == RECOVERY_MAGIC; /* read at boot before the shell starts */
}

static void reboot_recovery(void *ctx)
{
    (void)ctx;
    s_recovery_magic = RECOVERY_MAGIC;
    esp_restart();
}

static bool load(void *ctx, const char *key, void *buf, size_t len)
{
    (void)ctx;
    (void)key;
    giii_save_info_t info;
    return s_cfg.saves != NULL &&
           giii_save_read(s_cfg.saves, "shell", buf, (uint32_t)len, &info) == GIII_OK &&
           info.length == len;
}

static void save(void *ctx, const char *key, const void *buf, size_t len)
{
    (void)ctx;
    (void)key;
    if (s_cfg.saves != NULL) {
        (void)giii_save_write(s_cfg.saves, "shell", 1, buf, (uint32_t)len);
    }
}

/* --- lifecycle ----------------------------------------------------------------------------- */

/* --- settings and profiles (#24) ----------------------------------------------------------- */

static giii_settings_t *s_set;        /* heap (PSRAM): ~200 KB with the parsed profiles */
static giii_set_profile_t *s_set_tmp; /* the profile being planned / enabled */
static uint32_t s_set_pushed;

static bool set_has_feature(void *ctx, const char *f)
{
    (void)ctx;
    return giii_board_feature(s_cfg.board, f) != GIII_FEATURE_UNSUPPORTED;
}

static bool set_has_package(void *ctx, const char *id, const char *type)
{
    (void)ctx;
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    const giii_pkgrec_t *r = pm != NULL ? giii_pkgmgr_find(pm, id) : NULL;
    return r != NULL &&
           (type[0] == '\0' || strcmp(giii_pkg_type_name((giii_pkg_type_t)r->type), type) == 0);
}

/* profile.json of an installed profile package (settings.json before #24) */
static giii_err_t set_loader(void *ctx, const char *id, char **json, size_t *len)
{
    (void)ctx;
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    const giii_pkgrec_t *r = pm != NULL ? giii_pkgmgr_find(pm, id) : NULL;
    if (r == NULL || r->type != GIII_PKG_PROFILE) {
        return GIII_ERR_NOT_FOUND;
    }
    char path[200];
    uint8_t *data = NULL;
    (void)snprintf(path, sizeof(path), "/packages/%s/%s/profile.json", r->id, r->dir);
    giii_err_t e = read_file(pm, path, GIII_SET_PROFILE_JSON_MAX, &data, len);
    if (e == GIII_ERR_NOT_FOUND) {
        (void)snprintf(path, sizeof(path), "/packages/%s/%s/settings.json", r->id, r->dir);
        e = read_file(pm, path, GIII_SET_PROFILE_JSON_MAX, &data, len);
    }
    *json = (char *)data;
    return e;
}

/* The effective settings onto the shell and the device. */
static void set_push(void)
{
    if (s_set == NULL || s_set->generation == s_set_pushed) {
        return;
    }
    s_set_pushed = s_set->generation;
    if (s_shell != NULL) {
        giii_shell_prefs_t p;
        giii_sset_prefs(s_set, giii_shell_prefs(s_shell), &p);
        giii_shell_set_prefs(s_shell, &p);
        set_brightness(NULL, p.brightness);
        set_volume(NULL, p.muted ? 0 : p.volume);
    }
    giii_set_val_t v;
    if (giii_settings_get(s_set, "home.widgets", &v, NULL) == GIII_OK) {
        ext_glue_widget_order(v.s); /* #25: the owner's (or a profile's) widget order */
    }
    if (s_cfg.power != NULL) {
        giii_power_policy_t pol;
        giii_power_policy_default(&pol);
        pol.dim_after_s = (uint32_t)giii_settings_int(s_set, "power.dim_after_s");
        pol.off_after_s = (uint32_t)giii_settings_int(s_set, "power.off_after_s");
        pol.light_after_s = (uint32_t)giii_settings_int(s_set, "power.sleep_after_s");
        char why[96];
        if (giii_power_set_policy(s_cfg.power, &pol, why, sizeof(why)) != GIII_OK) {
            ESP_LOGW(TAG, "power settings refused: %s", why);
        }
    }
}

/* Settings > Extensions: one widget up on Home, kept as the owner's home.widgets. */
static int widget_up(void *ctx, uint32_t i)
{
    (void)ctx;
    giii_set_val_t v = {0};
    giii_err_t e = ext_glue_widget_up(i, v.s, sizeof(v.s));
    char why[96];
    if (e == GIII_OK && s_set != NULL) {
        e = giii_settings_set_user(s_set, "home.widgets", &v, why, sizeof(why));
        set_push();
    }
    return e;
}

static int profile_plan(void *ctx, const char *id, giii_sh_plan_row_t *rows, uint8_t max,
                        uint8_t *n, bool *trial)
{
    (void)ctx;
    if (bus_glue_is_hardware(id)) {
        *trial = false; /* a hardware profile (#26): ports and devices, checked first */
        return bus_glue_plan(id, rows, max, n);
    }
    char *json = NULL;
    size_t len = 0;
    char why[160] = "";
    giii_err_t e = s_set != NULL ? set_loader(NULL, id, &json, &len) : GIII_ERR_UNAVAILABLE;
    if (e == GIII_OK) {
        e = giii_settings_parse_profile(s_set, id, json, len, s_set_tmp, why, sizeof(why));
    }
    free(json);
    if (e != GIII_OK) {
        ESP_LOGW(TAG, "profile %s refused: %s", id, why);
        return e;
    }
    giii_plan_t *plan =
        heap_caps_malloc_prefer(sizeof(*plan), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (plan == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_settings_plan(s_set, s_set_tmp, plan);
    giii_sset_plan_rows(s_set, plan, giii_shell_prefs(s_shell)->lang, rows, max, n);
    *trial = plan->needs_trial;
    heap_caps_free(plan);
    return GIII_OK;
}

static int profile_enable(void *ctx, const char *id, bool *trial)
{
    (void)ctx;
    if (bus_glue_is_hardware(id)) {
        *trial = false;
        return bus_glue_apply(id);
    }
    if (s_set == NULL || strcmp(s_set_tmp->id, id) != 0) {
        return GIII_ERR_STATE; /* plan first: the owner saw what changes */
    }
    giii_err_t e = giii_settings_enable(s_set, s_set_tmp, esp_timer_get_time(), trial);
    set_push();
    return e;
}

static int profile_end_trial(void *ctx, bool keep)
{
    (void)ctx;
    giii_err_t e = keep ? giii_settings_confirm(s_set) : giii_settings_undo(s_set);
    set_push();
    return e;
}

static bool profile_active(void *ctx, uint32_t i, char id[65])
{
    (void)ctx;
    if (s_set == NULL || i >= s_set->st.nactive) {
        return false;
    }
    (void)snprintf(id, 65, "%s", s_set->st.active[i]);
    return true;
}

static int profile_disable(void *ctx, const char *id)
{
    (void)ctx;
    giii_err_t e = giii_settings_disable(s_set, id);
    set_push();
    return e;
}

static int settings_undo(void *ctx)
{
    (void)ctx;
    giii_err_t e = giii_settings_undo(s_set);
    set_push();
    return e;
}

static void setting_changed(void *ctx, const char *key, const char *value)
{
    (void)ctx;
    if (s_set != NULL && giii_sset_changed(s_set, key, value) == GIII_OK) {
        s_set_pushed = s_set->generation; /* the shell already shows it */
    }
}

size_t shell_glue_settings_export(char *out, size_t cap)
{
    return s_set != NULL ? giii_settings_export(s_set, out, cap) : 0;
}

static void settings_start(void)
{
    s_set = heap_caps_calloc_prefer(1, sizeof(*s_set), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    s_set_tmp =
        heap_caps_calloc_prefer(1, sizeof(*s_set_tmp), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s_set == NULL || s_set_tmp == NULL) {
        ESP_LOGE(TAG, "no memory for settings: profiles are off");
        s_set = NULL;
        return;
    }
    giii_set_env_t env = {set_has_feature, set_has_package, NULL};
    giii_settings_init(s_set, &env, s_cfg.saves);
    giii_settings_register_os(s_set);
    bool reverted = false;
    giii_err_t e = giii_settings_load(s_set, set_loader, NULL, &reverted);
    ESP_LOGI(TAG, "settings: %u, %u profile(s) enabled (%s)%s", (unsigned)s_set->ndesc,
             (unsigned)s_set->st.nactive, giii_err_name(e),
             reverted ? "; a change on trial was undone" : "");
}

void shell_glue_start(const shell_glue_config_t *cfg)
{
    s_cfg = *cfg;
    settings_start(); /* also without a display: USB export, power settings */
    if (cfg->comp == NULL) {
        ESP_LOGW(TAG, "no display: the shell does not start"); /* QEMU, or a panel fault */
        return;
    }
    s_px = heap_caps_malloc_prefer(320 * 240 * 2, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s_px == NULL) {
        ESP_LOGE(TAG, "no memory for the shell");
        return;
    }
    giii_canvas_init(&s_canvas, s_px, 320, 240, 320);
    giii_shell_ops_t ops = {.status = status,
                            .sd_drive = sd_drive,
                            .sd_exported = sd_exported,
                            .sd_format = sd_format,
                            .wifi_join = wifi_join,
                            .wifi_scan = wifi_scan,
                            .wifi_scan_item = wifi_scan_item,
                            .file_item = file_item,
                            .file_chosen = file_chosen,
                            .text_session = text_session,
#if CONFIG_GIII_PROFILE_HARDWARE_TEST
                            .hardware_item = hardware_item,
                            .hardware_check = hardware_check,
#endif
                            .installed = installed,
                            .pkg_icon = pkg_icon,
                            .pkg_about = pkg_about,
                            .catalog = catalog,
                            .get = get,
                            .get_replace = get_replace,
                            .native_consent = native_consent,
                            .native_enable = native_enable,
                            .launch = launch,
                            .uninstall = uninstall,
                            .apply_theme = apply_theme,
                            .delete_saves = delete_saves,
                            .app_perms = app_perms,
                            .revoke = revoke,
                            .stop_app = stop_app,
                            .set_volume = set_volume,
                            .set_brightness = set_brightness,
                            .set_airplane = set_airplane,
                            .usb_drive = usb_drive,
                            .diagnostics = diagnostics,
                            .export_diagnostics = export_diagnostics,
                            .factory_reset = factory_reset,
                            .reboot_recovery = reboot_recovery,
                            .load = load,
                            .save = save,
                            .theme_style = theme_style,
                            .ui_sound = ui_sound,
                            .profile_plan = profile_plan,
                            .profile_enable = profile_enable,
                            .profile_end_trial = profile_end_trial,
                            .profile_active = profile_active,
                            .profile_disable = profile_disable,
                            .settings_undo = settings_undo,
                            .setting_changed = setting_changed};
    ext_glue_shell_ops(&ops); /* widgets, Settings > Extensions, the chooser (#25) */
    if (ops.ext_item != NULL) {
        ops.widget_up = widget_up;
    }
    ops.usb_mode = usb_mode; /* USB OTG modes (#21) */
    s_theme =
        heap_caps_calloc_prefer(1, sizeof(*s_theme), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    s_shell = giii_shell_create(&ops, &s_canvas);
    if (s_shell == NULL) {
        return;
    }
    set_push(); /* the settings the profiles and the owner chose */
    if (s_set != NULL && s_set->dropped[0]) {
        shell_glue_notify(GIII_ERR_NOT_FOUND, s_set->dropped); /* a profile went away */
    }
    if (s_recovery_magic == RECOVERY_MAGIC) {
        s_recovery_magic = 0;
        giii_shell_notify(s_shell, 0, "recovery");
    }
    if (giii_comp_add(cfg->comp, GIII_OWNER_OS, GIII_LAYER_SYSTEM, &s_canvas, 0, 0, 10, -1,
                      &s_layer) == GIII_OK) {
        s_visible = true;
    }
    ESP_LOGI(TAG, "shell started (%s)", giii_shell_screen_name(giii_shell_screen(s_shell)));
}

bool shell_glue_visible(void)
{
    return s_shell != NULL && s_visible;
}

void shell_glue_input(const giii_input_event_t *ev)
{
    if (shell_glue_visible()) {
        giii_shell_input(s_shell, ev);
    }
}

void shell_glue_home(void)
{
    ext_glue_home(); /* a replacement Home in front makes way */
    if (s_shell != NULL) {
        giii_shell_home(s_shell);
    }
}

void shell_glue_notify(int err, const char *what)
{
    if (s_shell != NULL) {
        giii_shell_notify(s_shell, err, what);
    }
}

void shell_glue_packages_changed(void)
{
    if (s_shell != NULL) {
        giii_shell_packages_changed(s_shell);
    }
}

void shell_glue_poll(int64_t now_us)
{
    if (s_shell == NULL || s_cfg.comp == NULL) {
        return;
    }
    if (s_picker_resume != GIII_OWNER_NONE) {
        giii_app_instance_t *app = giii_sup_app(s_cfg.sup, s_picker_resume);
        if (app == NULL || app->launches != s_picker_launches || app->state >= GIII_APP_STOPPING)
            s_picker_resume = GIII_OWNER_NONE;
        else if (app->state == GIII_APP_SUSPENDED) {
            (void)giii_sup_resume(s_cfg.sup, s_picker_resume, true);
            s_picker_resume = GIII_OWNER_NONE;
        }
    }
    if (s_picker_done != NULL) {
        giii_app_instance_t *app = giii_sup_app(s_cfg.sup, s_picker_owner);
        if (app == NULL || app->launches != s_picker_launches || app->state >= GIII_APP_STOPPING) {
            s_picker_done = NULL;
            s_picker_owner = GIII_OWNER_NONE;
            giii_shell_home(s_shell); /* do not call a departed app's callback */
        }
    }
    giii_sup_diag_t d;
    giii_sup_diag(s_cfg.sup, &d);
    bool want = d.foreground == GIII_OWNER_NONE; /* no app in front: the shell is the screen */
    if (want != s_visible) {
        giii_app_instance_t *fg = giii_sup_app(s_cfg.sup, d.foreground);
        ESP_LOGI(TAG, "shell %s (foreground: %s)", want ? "shown" : "hidden",
                 fg != NULL && fg->desc != NULL ? fg->desc->id : "none");
        s_visible = want;
        (void)giii_comp_show(s_cfg.comp, GIII_OWNER_OS, s_layer, want);
        if (want && s_open_pending != 0) {
            (void)giii_shell_open(s_shell, s_open_pending); /* a replacement Home asked */
        } else if (want) {
            giii_shell_home(s_shell);
        }
        s_open_pending = 0;
        (void)giii_comp_compose(s_cfg.comp);
    }
    giii_shell_tick(s_shell, now_us);
    if (s_visible && giii_shell_render(s_shell)) {
        (void)giii_comp_damage(s_cfg.comp, GIII_OWNER_OS, s_layer, (giii_rect_t){0, 0, 320, 240});
        (void)giii_comp_compose(s_cfg.comp);
    }
}

/* --- for the extension glue (#25) ----------------------------------------------------------- */

uint8_t shell_glue_lang(void)
{
    return s_shell != NULL ? giii_shell_prefs(s_shell)->lang : (uint8_t)GIII_LANG_JA;
}

bool shell_glue_at_home(void)
{
    return shell_glue_visible() && giii_shell_screen(s_shell) == GIII_SCR_HOME;
}

int shell_glue_launch(const char *id)
{
    return launch(NULL, id);
}

void shell_glue_open(uint8_t screen)
{
    if (s_shell == NULL) {
        return;
    }
    if (s_visible) {
        (void)giii_shell_open(s_shell, screen);
    } else {
        s_open_pending = screen; /* once the app in front has gone */
    }
}

void shell_glue_choose(const char *what, const char names[][48], uint8_t n)
{
    if (s_shell != NULL) {
        giii_shell_choose(s_shell, what, names, n);
    }
}
