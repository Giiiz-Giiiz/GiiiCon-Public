/* The OS's settings (#24) and the ones apps declare in settings.json. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/json.h"
#include "giii/settings.h"

static const char *const LANGS[] = {"ja", "en"};
static const char *const HOMES[] = {"theme", "list", "grid", "large"};

#define E GIII_SETF_EXPORTABLE

static void add(giii_settings_t *s, const char *key, uint8_t type, uint8_t flags, int32_t def,
                int32_t min, int32_t max, const char *ja, const char *en)
{
    giii_set_desc_t d = {.type = type, .flags = flags, .def = def, .min = min, .max = max};
    (void)snprintf(d.key, sizeof(d.key), "%s", key);
    (void)snprintf(d.label_ja, sizeof(d.label_ja), "%s", ja);
    (void)snprintf(d.label_en, sizeof(d.label_en), "%s", en);
    (void)giii_settings_register(s, &d);
}

static giii_set_desc_t *last(giii_settings_t *s)
{
    return &s->desc[s->ndesc - 1];
}

static void add_enum(giii_settings_t *s, const char *key, const char *const *names, uint8_t n,
                     const char *ja, const char *en)
{
    giii_set_desc_t d = {
        .type = GIII_SET_ENUM, .flags = E, .max = n - 1, .names = names, .nnames = n};
    (void)snprintf(d.key, sizeof(d.key), "%s", key);
    (void)snprintf(d.label_ja, sizeof(d.label_ja), "%s", ja);
    (void)snprintf(d.label_en, sizeof(d.label_en), "%s", en);
    (void)giii_settings_register(s, &d);
}

void giii_settings_register_os(giii_settings_t *s)
{
    add(s, "display.brightness", GIII_SET_INT, E, 70, 5, 100, "画面の明るさ", "Brightness");
    (void)snprintf(last(s)->feature, sizeof(last(s)->feature), "display");
    add(s, "display.large_text", GIII_SET_BOOL, E, 0, 0, 1, "文字を大きく", "Large text");
    add(s, "display.high_contrast", GIII_SET_BOOL, E, 0, 0, 1, "ハイコントラスト", "High contrast");
    add(s, "display.reduced_motion", GIII_SET_BOOL, E, 0, 0, 1, "動きを減らす", "Reduce motion");
    add(s, "sound.volume", GIII_SET_INT, E, 60, 0, 100, "音量", "Volume");
    add(s, "sound.muted", GIII_SET_BOOL, E, 0, 0, 1, "消音", "Mute");
    add(s, "input.left_handed", GIII_SET_BOOL, E | GIII_SETF_PREVIEW, 0, 0, 1, "左手で操作",
        "Left-handed");
    add(s, "input.controller_only", GIII_SET_BOOL, E | GIII_SETF_PREVIEW, 0, 0, 1,
        "コントローラだけで操作", "Controller only");
    add(s, "input.profile", GIII_SET_STRING, E | GIII_SETF_PREVIEW | GIII_SETF_PACKAGE, 0, 0, 0,
        "入力の割り当て", "Input mapping");
    (void)snprintf(last(s)->pkg_type, sizeof(last(s)->pkg_type), "profile");
    add(s, "power.dim_after_s", GIII_SET_INT, E, 30, 0, 600, "暗くするまで（秒）", "Dim after (s)");
    add(s, "power.off_after_s", GIII_SET_INT, E, 60, 0, 1800, "画面を消すまで（秒）",
        "Screen off after (s)");
    add(s, "power.sleep_after_s", GIII_SET_INT, E, 300, 0, 3600, "スリープまで（秒）",
        "Sleep after (s)");
    add(s, "power.saver", GIII_SET_BOOL, E, 0, 0, 1, "省電力", "Power saver");
    add_enum(s, "shell.language", LANGS, 2, "言語", "Language");
    add(s, "shell.theme", GIII_SET_STRING, E | GIII_SETF_PREVIEW | GIII_SETF_PACKAGE, 0, 0, 0,
        "テーマ", "Theme");
    (void)snprintf(last(s)->pkg_type, sizeof(last(s)->pkg_type), "theme");
    add_enum(s, "home.layout", HOMES, 4, "Home の配置", "Home layout");
    add(s, "home.favorites", GIII_SET_LIST, E | GIII_SETF_PACKAGE, 0, 0, 0, "お気に入り",
        "Favourites");
    (void)snprintf(last(s)->pkg_type, sizeof(last(s)->pkg_type), "app");
    add(s, "home.widgets", GIII_SET_LIST, E | GIII_SETF_PACKAGE, 0, 0, 0, "Home のウィジェット",
        "Home widgets");
    (void)snprintf(last(s)->pkg_type, sizeof(last(s)->pkg_type), "widget");
    add(s, "net.airplane", GIII_SET_BOOL, E, 0, 0, 1, "機内モード", "Airplane mode");
    add(s, "time.timezone", GIII_SET_STRING, E, 0, 0, 0, "時間帯", "Time zone");
    (void)snprintf(last(s)->def_str, sizeof(last(s)->def_str), "Asia/Tokyo");
    /* not portable: these belong to one person or one unit, never to a profile */
    add(s, "net.wifi_ssid", GIII_SET_STRING, GIII_SETF_DEVICE_LOCAL, 0, 0, 0, "Wi-Fi の接続先",
        "Wi-Fi network");
    add(s, "net.wifi_password", GIII_SET_STRING, GIII_SETF_SECRET, 0, 0, 0, "Wi-Fi のパスワード",
        "Wi-Fi password");
    add(s, "net.ble_bonds", GIII_SET_STRING, GIII_SETF_SECRET, 0, 0, 0, "Bluetooth のペア",
        "Bluetooth bonds");
    add(s, "account.token", GIII_SET_STRING, GIII_SETF_SECRET, 0, 0, 0, "アカウントの token",
        "Account token");
    add(s, "device.id", GIII_SET_STRING, GIII_SETF_DEVICE_LOCAL, 0, 0, 0, "端末の ID", "Device id");
    add(s, "device.name", GIII_SET_STRING, GIII_SETF_DEVICE_LOCAL, 0, 0, 0, "端末の名前",
        "Device name");
    add(s, "sensor.imu_calibration", GIII_SET_STRING, GIII_SETF_DEVICE_LOCAL, 0, 0, 0, "IMU の校正",
        "IMU calibration");
    add(s, "time.wall_offset", GIII_SET_INT, GIII_SETF_DEVICE_LOCAL, 0, -2147483647, 2147483647,
        "時計の補正", "Clock offset");
}

/* --- app settings ------------------------------------------------------------------------------
 */

static bool name_ok(const char *s)
{
    if (*s == '\0' || strlen(s) > 24) {
        return false;
    }
    for (; *s; s++) {
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '_')) {
            return false;
        }
    }
    return true;
}

static giii_err_t fail(char *why, size_t n, const char *fmt, const char *a)
{
    (void)snprintf(why, n, fmt, a);
    return GIII_ERR_INVALID_ARG;
}

giii_err_t giii_settings_register_app(giii_settings_t *s, const char *app_id, const char *json,
                                      size_t len, char *why, size_t why_len)
{
    giii_json_tok_t *toks = malloc(sizeof(giii_json_tok_t) * 256);
    if (toks == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_json_t j;
    giii_err_t err = GIII_OK;
    if (giii_json_parse(&j, json, len, toks, 256, 5) != GIII_OK ||
        toks[0].type != GIII_JSON_OBJECT) {
        err = fail(why, why_len, "%s: settings.json is not a JSON object", app_id);
        goto out;
    }
    int list = giii_json_find(&j, 0, "settings");
    uint32_t schema = 0;
    int sch = giii_json_find(&j, 0, "schema");
    if (sch < 0 || giii_json_u32(&j, sch, &schema) != GIII_OK || schema != 1 || list < 0 ||
        toks[list].type != GIII_JSON_ARRAY || toks[list].count > 16) {
        err = fail(why, why_len, "%s: settings.json needs schema 1 and up to 16 settings", app_id);
        goto out;
    }
    for (uint32_t i = 0; i < toks[list].count && err == GIII_OK; i++) {
        int o = giii_json_index(&j, list, i);
        char name[32] = "", type[12] = "";
        giii_set_desc_t d = {0};
        int k = o >= 0 && toks[o].type == GIII_JSON_OBJECT ? giii_json_find(&j, o, "key") : -1;
        int t = o >= 0 && toks[o].type == GIII_JSON_OBJECT ? giii_json_find(&j, o, "type") : -1;
        if (k < 0 || t < 0 || giii_json_str(&j, k, name, sizeof(name)) != GIII_OK ||
            giii_json_str(&j, t, type, sizeof(type)) != GIII_OK || !name_ok(name)) {
            err = fail(why, why_len, "%s: every setting needs key (a-z 0-9 _) and type", app_id);
            break;
        }
        (void)snprintf(d.key, sizeof(d.key), "app.%.64s.%.24s", app_id, name);
        d.type = strcmp(type, "bool") == 0     ? GIII_SET_BOOL
                 : strcmp(type, "int") == 0    ? GIII_SET_INT
                 : strcmp(type, "enum") == 0   ? GIII_SET_ENUM
                 : strcmp(type, "string") == 0 ? GIII_SET_STRING
                                               : 0;
        if (d.type == 0) {
            err = fail(why, why_len, "%s: type is bool, int, enum or string", name);
            break;
        }
        uint32_t u = 0;
        bool b = false;
        int f = giii_json_find(&j, o, "min");
        if (f >= 0 && giii_json_u32(&j, f, &u) == GIII_OK) {
            d.min = (int32_t)(u > INT32_MAX ? INT32_MAX : u);
        }
        d.max = d.type == GIII_SET_BOOL ? 1 : 1000000;
        f = giii_json_find(&j, o, "max");
        if (f >= 0 && giii_json_u32(&j, f, &u) == GIII_OK) {
            d.max = (int32_t)(u > INT32_MAX ? INT32_MAX : u); /* never wraps negative */
        }
        f = giii_json_find(&j, o, "values");
        if (d.type == GIII_SET_ENUM) {
            if (f < 0 || toks[f].type != GIII_JSON_ARRAY || toks[f].count == 0 ||
                toks[f].count > 8) {
                err = fail(why, why_len, "%s: an enum needs 1..8 values", name);
                break;
            }
            d.nnames = (uint8_t)toks[f].count;
            for (uint32_t n = 0; n < toks[f].count; n++) {
                (void)giii_json_str(&j, giii_json_index(&j, f, n), d.enum_names[n],
                                    sizeof(d.enum_names[n]));
            }
            d.max = d.nnames - 1;
        }
        f = giii_json_find(&j, o, "default");
        if (f >= 0) {
            if (d.type == GIII_SET_BOOL && giii_json_bool(&j, f, &b) == GIII_OK) {
                d.def = b;
            } else if (d.type == GIII_SET_INT && giii_json_u32(&j, f, &u) == GIII_OK) {
                d.def = (int32_t)(u > INT32_MAX ? INT32_MAX : u);
            } else if (d.type == GIII_SET_STRING) {
                (void)giii_json_str(&j, f, d.def_str, sizeof(d.def_str));
            } else if (d.type == GIII_SET_ENUM) {
                char v[16] = "";
                (void)giii_json_str(&j, f, v, sizeof(v));
                for (uint8_t n = 0; n < d.nnames; n++) {
                    d.def = strcmp(d.enum_names[n], v) == 0 ? n : d.def;
                }
            }
        }
        if (d.type == GIII_SET_INT && (d.def < d.min || d.def > d.max || d.min > d.max)) {
            err = fail(why, why_len, "%s: default outside min..max", name);
            break;
        }
        f = giii_json_find(&j, o, "exportable");
        if (f >= 0 && giii_json_bool(&j, f, &b) == GIII_OK && b) {
            d.flags |= GIII_SETF_EXPORTABLE;
        }
        f = giii_json_find(&j, o, "secret");
        if (f >= 0 && giii_json_bool(&j, f, &b) == GIII_OK && b) {
            d.flags = GIII_SETF_SECRET; /* a secret is never exportable */
        }
        int lab = giii_json_find(&j, o, "label");
        if (lab >= 0 && toks[lab].type == GIII_JSON_OBJECT) {
            int ja = giii_json_find(&j, lab, "ja"), en = giii_json_find(&j, lab, "en");
            if (ja >= 0) {
                (void)giii_json_str(&j, ja, d.label_ja, sizeof(d.label_ja));
            }
            if (en >= 0) {
                (void)giii_json_str(&j, en, d.label_en, sizeof(d.label_en));
            }
        }
        giii_err_t e = giii_settings_register(s, &d);
        if (e != GIII_OK && e != GIII_ERR_EXISTS) {
            err = fail(why, why_len, "%s: cannot register (registry full or invalid)", name);
        }
    }
out:
    free(toks);
    return err;
}
