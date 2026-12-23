#include "giii/ext.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/core/supervisor.h"
#include "giii/json.h"

#define PREFS_SLOT "extensions"
#define PREFS_SCHEMA 1
#define TRY_US (15LL * 1000 * 1000)
#define MAX_TOKS 400

static const giii_ext_point_info_t POINTS[GIII_EP_COUNT] = {
    /* widgets are small, cheap and see neither the camera nor the microphone */
    {"home.widget", 1, 128 * 1024, 4, true,
     GIII_PERM_CAMERA | GIII_PERM_MICROPHONE | GIII_PERM_BACKGROUND},
    /* a replacement shell is an app: no permission comes with the role */
    {"launcher.provider", 1, 512 * 1024, 0, false, 0},
    {"settings.page", 1, 256 * 1024, 0, false, GIII_PERM_BACKGROUND},
    {"file.viewer", 1, 512 * 1024, 0, false, GIII_PERM_BACKGROUND},
    {"share.target", 1, 512 * 1024, 0, false, GIII_PERM_BACKGROUND},
    /* what you type never leaves through a keyboard */
    {"input.method", 1, 128 * 1024, 0, false,
     GIII_PERM_NETWORK | GIII_PERM_BLUETOOTH | GIII_PERM_CAMERA | GIII_PERM_MICROPHONE},
    {"background.job", 1, 64 * 1024, 0, false, GIII_PERM_CAMERA | GIII_PERM_MICROPHONE},
};

const giii_ext_point_info_t *giii_ext_point(uint8_t point)
{
    return point < GIII_EP_COUNT ? &POINTS[point] : NULL;
}

uint32_t giii_ext_allowed_perms(uint8_t point, uint32_t granted)
{
    return point < GIII_EP_COUNT ? granted & ~POINTS[point].forbidden_perms : 0;
}

int giii_ext_point_find(const char *id)
{
    for (int i = 0; i < GIII_EP_COUNT; i++) {
        if (strcmp(POINTS[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

/* --- registry ------------------------------------------------------------------------------- */

void giii_ext_init(giii_ext_registry_t *r, giii_saves_t *store, bool safe_mode)
{
    memset(r, 0, sizeof(*r));
    r->store = store;
    r->safe_mode = safe_mode;
}

static void key_of(const giii_ext_t *e, char out[100])
{
    (void)snprintf(out, 100, "%.64s/%.32s", e->pkg, e->id);
}

static void save(giii_ext_registry_t *r)
{
    r->generation++;
    if (r->store != NULL) {
        (void)giii_save_write(r->store, PREFS_SLOT, PREFS_SCHEMA, &r->prefs, sizeof(r->prefs));
    }
}

giii_err_t giii_ext_load(giii_ext_registry_t *r, bool *reverted)
{
    if (reverted != NULL) {
        *reverted = false;
    }
    if (r->store == NULL) {
        return GIII_OK;
    }
    giii_save_info_t info;
    giii_err_t e = giii_save_read_compatible(r->store, PREFS_SLOT, PREFS_SCHEMA, &r->prefs,
                                             sizeof(r->prefs), &info);
    if (e != GIII_OK || info.length != sizeof(r->prefs)) {
        memset(&r->prefs, 0, sizeof(r->prefs));
        return e == GIII_ERR_NOT_FOUND ? GIII_OK : e;
    }
    if (r->prefs.launcher_pending[0]) {
        /* the power went (or the OS restarted) during a launcher trial: built-in again */
        r->prefs.launcher_pending[0] = '\0';
        if (reverted != NULL) {
            *reverted = true;
        }
        save(r);
    }
    return GIII_OK;
}

static bool prefs_disabled(const giii_ext_registry_t *r, const char *key)
{
    for (uint8_t i = 0; i < r->prefs.ndisabled; i++) {
        if (strcmp(r->prefs.disabled[i], key) == 0) {
            return true;
        }
    }
    return false;
}

static giii_err_t bad(char *why, size_t n, const char *fmt, const char *a)
{
    (void)snprintf(why, n, fmt, a);
    return GIII_ERR_INVALID_ARG;
}

static bool name_ok(const char *s)
{
    if (*s == '\0' || strlen(s) > 32) {
        return false;
    }
    for (; *s; s++) {
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_')) {
            return false;
        }
    }
    return true;
}

static bool type_ok(const char *t)
{
    const char *slash = strchr(t, '/');
    if (slash == NULL || slash == t || slash[1] == '\0' || strlen(t) >= 32) {
        return false;
    }
    for (const char *c = t; *c; c++) {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '/' || *c == '-' ||
              *c == '.' || *c == '+' || *c == '*')) {
            return false;
        }
    }
    return true;
}

static void str_field(const giii_json_t *j, int obj, const char *key, char *out, size_t cap)
{
    int t = giii_json_find(j, obj, key);
    if (t >= 0) {
        (void)giii_json_str(j, t, out, cap);
    }
}

/* One contribution object into `e`; refusals name the rule. */
static giii_err_t parse_one(const giii_json_t *j, int o, giii_ext_t *e, char *why, size_t n)
{
    static const char *const KEYS[] = {"point",   "id",       "name", "entry",
                                       "types",   "size",     "fps",  "languages",
                                       "every_s", "priority", "api",  "$comment"};
    if (o < 0 || j->toks[o].type != GIII_JSON_OBJECT) {
        return bad(why, n, "contributes.json: every contribution is an object%s", "");
    }
    int t = o + 1;
    for (uint32_t k = 0; k < j->toks[o].count; k++) {
        bool known = false;
        for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]) && !known; i++) {
            known = giii_json_eq(j, t, KEYS[i]);
        }
        if (!known) {
            char key[32] = "";
            (void)giii_json_str(j, t, key, sizeof(key));
            return bad(why, n, "contributes.json: unknown key %s", key);
        }
        t = (int)j->toks[t + 1].next;
    }
    char point[32] = "";
    str_field(j, o, "point", point, sizeof(point));
    int p = giii_ext_point_find(point);
    if (p < 0) {
        return bad(why, n, "contributes.json: no extension point \"%s\" on this OS", point);
    }
    e->point = (uint8_t)p;
    uint32_t api = 1;
    int at = giii_json_find(j, o, "api");
    if (at >= 0 && (giii_json_u32(j, at, &api) != GIII_OK || api == 0)) {
        return bad(why, n, "contributes.json: api is a version number%s", "");
    }
    if (api > POINTS[p].api) {
        (void)snprintf(why, n, "%s needs %s version %u; this OS has %u: update the OS", point,
                       point, (unsigned)api, (unsigned)POINTS[p].api);
        return GIII_ERR_INCOMPATIBLE;
    }
    str_field(j, o, "id", e->id, sizeof(e->id));
    if (!name_ok(e->id)) {
        return bad(why, n, "contributes.json: id is 1..32 of a-z 0-9 - _ (%s)", point);
    }
    int nm = giii_json_find(j, o, "name");
    if (nm >= 0 && j->toks[nm].type == GIII_JSON_OBJECT) {
        str_field(j, nm, "ja", e->name_ja, sizeof(e->name_ja));
        str_field(j, nm, "en", e->name_en, sizeof(e->name_en));
    }
    str_field(j, o, "entry", e->entry, sizeof(e->entry));
    if (e->entry[0] && (strstr(e->entry, "..") != NULL || e->entry[0] == '/')) {
        return bad(why, n, "contributes.json: entry is a file of the package (%s)", e->entry);
    }
    int ty = giii_json_find(j, o, "types");
    if (p == GIII_EP_FILE_VIEWER || p == GIII_EP_SHARE_TARGET) {
        if (ty < 0 || j->toks[ty].type != GIII_JSON_ARRAY || j->toks[ty].count == 0 ||
            j->toks[ty].count > GIII_EXT_TYPES) {
            return bad(why, n, "%s needs 1..4 types (\"image/bmp\", \"text/*\")", point);
        }
        for (uint32_t i = 0; i < j->toks[ty].count; i++) {
            char tt[32] = "";
            if (giii_json_str(j, giii_json_index(j, ty, i), tt, sizeof(tt)) != GIII_OK ||
                !type_ok(tt)) {
                return bad(why, n, "contributes.json: \"%s\" is not a type like image/bmp", tt);
            }
            (void)snprintf(e->types[e->ntypes++], sizeof(e->types[0]), "%s", tt);
        }
    }
    e->w = e->h = 1;
    if (p == GIII_EP_HOME_WIDGET) {
        char size[8] = "1x1";
        str_field(j, o, "size", size, sizeof(size));
        if (strcmp(size, "1x1") != 0 && strcmp(size, "2x1") != 0) {
            return bad(why, n, "home.widget size is 1x1 or 2x1 (%s)", size);
        }
        e->w = (uint8_t)(size[0] - '0');
        uint32_t fps = 1;
        int ft = giii_json_find(j, o, "fps");
        if (ft >= 0 &&
            (giii_json_u32(j, ft, &fps) != GIII_OK || fps == 0 || fps > POINTS[p].fps_max)) {
            return bad(why, n, "home.widget fps is 1..4%s", "");
        }
        e->fps = (uint8_t)fps;
    }
    if (p == GIII_EP_BACKGROUND_JOB) {
        int et = giii_json_find(j, o, "every_s");
        if (et < 0 || giii_json_u32(j, et, &e->every_s) != GIII_OK || e->every_s < 300 ||
            e->every_s > 86400) {
            return bad(why, n, "background.job every_s is 300..86400%s", "");
        }
    }
    if (p == GIII_EP_INPUT_METHOD) {
        int lt = giii_json_find(j, o, "languages");
        for (uint32_t i = 0; lt >= 0 && i < j->toks[lt].count && i < 2; i++) {
            (void)giii_json_str(j, giii_json_index(j, lt, i), e->languages[i],
                                sizeof(e->languages[i]));
        }
    }
    uint32_t prio = 0;
    int pt = giii_json_find(j, o, "priority");
    if (pt >= 0 && giii_json_u32(j, pt, &prio) == GIII_OK && prio <= 10) {
        e->priority = (int8_t)prio; /* a package can rank its own, not outrank the owner */
    }
    return GIII_OK;
}

void giii_ext_remove_package(giii_ext_registry_t *r, const char *pkg)
{
    bool changed = false;
    for (int i = 0; i < GIII_EXT_MAX; i++) {
        giii_ext_t *e = &r->ext[i];
        if (e->used && strcmp(e->pkg, pkg) == 0) {
            char key[100];
            key_of(e, key);
            if (strcmp(r->prefs.launcher, key) == 0 ||
                strcmp(r->prefs.launcher_pending, key) == 0) {
                r->prefs.launcher[0] = r->prefs.launcher_pending[0] = '\0';
            }
            for (uint8_t d = 0; d < r->prefs.ndefaults; d++) {
                if (strcmp(r->prefs.defaults[d][1], key) == 0) {
                    memmove(&r->prefs.defaults[d], &r->prefs.defaults[d + 1],
                            sizeof(r->prefs.defaults[0]) * (size_t)(r->prefs.ndefaults - d - 1));
                    r->prefs.ndefaults--;
                    d--;
                }
            }
            uint16_t gen = e->gen;
            memset(e, 0, sizeof(*e));
            e->gen = (uint16_t)(gen + 1); /* old handles stop matching */
            changed = true;
        }
    }
    if (changed) {
        save(r);
    }
}

giii_err_t giii_ext_add_package(giii_ext_registry_t *r, const char *pkg, const char *json,
                                size_t len, char *why, size_t why_len)
{
    if (len > GIII_EXT_JSON_MAX) {
        (void)snprintf(why, why_len, "contributes.json is over %d bytes", GIII_EXT_JSON_MAX);
        return GIII_ERR_NO_SPACE;
    }
    giii_json_tok_t *toks = malloc(sizeof(giii_json_tok_t) * MAX_TOKS);
    giii_ext_t *parsed = calloc(GIII_EXT_PER_PKG, sizeof(*parsed));
    if (toks == NULL || parsed == NULL) {
        free(toks);
        free(parsed);
        return GIII_ERR_NO_MEM;
    }
    giii_json_t j;
    giii_err_t err = GIII_OK;
    int list = -1;
    uint32_t schema = 0;
    if (giii_json_parse(&j, json, len, toks, MAX_TOKS, 5) != GIII_OK ||
        toks[0].type != GIII_JSON_OBJECT) {
        (void)snprintf(why, why_len, "contributes.json is not a JSON object");
        err = GIII_ERR_CORRUPT;
        goto out;
    }
    int sch = giii_json_find(&j, 0, "schema");
    list = giii_json_find(&j, 0, "contributes");
    if (sch < 0 || giii_json_u32(&j, sch, &schema) != GIII_OK || schema != 1 || list < 0 ||
        toks[list].type != GIII_JSON_ARRAY || toks[list].count == 0 ||
        toks[list].count > GIII_EXT_PER_PKG) {
        (void)snprintf(why, why_len, "contributes.json needs schema 1 and 1..%d contributions",
                       GIII_EXT_PER_PKG);
        err = GIII_ERR_INVALID_ARG;
        goto out;
    }
    uint32_t n = toks[list].count;
    for (uint32_t i = 0; i < n && err == GIII_OK; i++) {
        err = parse_one(&j, giii_json_index(&j, list, i), &parsed[i], why, why_len);
        for (uint32_t k = 0; k < i && err == GIII_OK; k++) {
            if (strcmp(parsed[k].id, parsed[i].id) == 0) {
                err = bad(why, why_len, "contributes.json: id %s is used twice", parsed[i].id);
            }
        }
    }
    if (err != GIII_OK) {
        goto out;
    }
    /* free slots, counting the ones this package will release */
    uint32_t free_slots = 0;
    for (int i = 0; i < GIII_EXT_MAX; i++) {
        free_slots += !r->ext[i].used || strcmp(r->ext[i].pkg, pkg) == 0;
    }
    if (free_slots < n) {
        (void)snprintf(why, why_len, "the device has room for %d contributions", GIII_EXT_MAX);
        err = GIII_ERR_NO_SPACE;
        goto out;
    }
    /* an update replaces the old version's contributions; their handles go stale */
    giii_ext_prefs_t keep = r->prefs;
    giii_ext_remove_package(r, pkg);
    r->prefs = keep; /* the owner's choices survive an update of the same package */
    for (uint32_t i = 0; i < n; i++) {
        for (int s = 0; s < GIII_EXT_MAX; s++) {
            if (!r->ext[s].used) {
                uint16_t gen = r->ext[s].gen;
                r->ext[s] = parsed[i];
                r->ext[s].used = true;
                r->ext[s].gen = gen;
                (void)snprintf(r->ext[s].pkg, sizeof(r->ext[s].pkg), "%s", pkg);
                char key[100];
                key_of(&r->ext[s], key);
                r->ext[s].disabled = prefs_disabled(r, key);
                break;
            }
        }
    }
    save(r);
out:
    free(toks);
    free(parsed);
    return err;
}

bool giii_ext_valid(const giii_ext_registry_t *r, giii_ext_handle_t h)
{
    return h.idx < GIII_EXT_MAX && r->ext[h.idx].used && r->ext[h.idx].gen == h.gen;
}

const giii_ext_t *giii_ext_get(const giii_ext_registry_t *r, giii_ext_handle_t h)
{
    return giii_ext_valid(r, h) ? &r->ext[h.idx] : NULL;
}

static bool point_allowed(const giii_ext_registry_t *r, uint8_t point)
{
    /* safe mode: the built-in shell only, nothing a package adds to it (#28) */
    return !r->safe_mode || !(point == GIII_EP_HOME_WIDGET || point == GIII_EP_LAUNCHER ||
                              point == GIII_EP_BACKGROUND_JOB || point == GIII_EP_INPUT_METHOD);
}

bool giii_ext_nth(const giii_ext_registry_t *r, uint8_t point, uint32_t i, bool enabled_only,
                  giii_ext_handle_t *out)
{
    uint32_t seen = 0;
    for (uint16_t k = 0; k < GIII_EXT_MAX; k++) {
        const giii_ext_t *e = &r->ext[k];
        if (!e->used || e->point != point ||
            (enabled_only && (e->disabled || !point_allowed(r, point)))) {
            continue;
        }
        if (seen++ == i) {
            *out = (giii_ext_handle_t){k, e->gen};
            return true;
        }
    }
    return false;
}

giii_err_t giii_ext_set_enabled(giii_ext_registry_t *r, giii_ext_handle_t h, bool on)
{
    if (!giii_ext_valid(r, h)) {
        return GIII_ERR_STALE_HANDLE;
    }
    giii_ext_t *e = &r->ext[h.idx];
    char key[100];
    key_of(e, key);
    e->disabled = !on;
    e->fails = 0;
    e->why[0] = '\0';
    for (uint8_t i = 0; i < r->prefs.ndisabled; i++) {
        if (strcmp(r->prefs.disabled[i], key) == 0) {
            memmove(&r->prefs.disabled[i], &r->prefs.disabled[i + 1],
                    sizeof(r->prefs.disabled[0]) * (size_t)(r->prefs.ndisabled - i - 1));
            r->prefs.ndisabled--;
            break;
        }
    }
    if (!on && r->prefs.ndisabled < GIII_EXT_MAX) {
        (void)snprintf(r->prefs.disabled[r->prefs.ndisabled++], 100, "%s", key);
    }
    if (!on && strcmp(r->prefs.launcher, key) == 0) {
        r->prefs.launcher[0] = '\0';
    }
    save(r);
    return GIII_OK;
}

void giii_ext_failed(giii_ext_registry_t *r, giii_ext_handle_t h, const char *why)
{
    if (!giii_ext_valid(r, h)) {
        return;
    }
    giii_ext_t *e = &r->ext[h.idx];
    if (++e->fails >= GIII_EXT_FAILS_TO_DISABLE) {
        (void)giii_ext_set_enabled(r, h, false);
        (void)snprintf(e->why, sizeof(e->why), "%s", why);
    }
    r->generation++;
}

void giii_ext_ok(giii_ext_registry_t *r, giii_ext_handle_t h)
{
    if (giii_ext_valid(r, h)) {
        r->ext[h.idx].fails = 0;
    }
}

/* --- intents ------------------------------------------------------------------------------------
 */

static bool type_match(const char *pattern, const char *type)
{
    size_t n = strlen(pattern);
    if (n >= 2 && pattern[n - 1] == '*' && pattern[n - 2] == '/') {
        return strncmp(pattern, type, n - 1) == 0; /* a "type/ + *" wildcard */
    }
    return strcmp(pattern, type) == 0;
}

bool giii_ext_default(const giii_ext_registry_t *r, const char *type, giii_ext_handle_t *out)
{
    for (uint8_t d = 0; d < r->prefs.ndefaults; d++) {
        if (strcmp(r->prefs.defaults[d][0], type) != 0) {
            continue;
        }
        for (uint16_t k = 0; k < GIII_EXT_MAX; k++) {
            char key[100];
            if (!r->ext[k].used || r->ext[k].disabled) {
                continue;
            }
            key_of(&r->ext[k], key);
            if (strcmp(key, r->prefs.defaults[d][1]) == 0) {
                *out = (giii_ext_handle_t){k, r->ext[k].gen};
                return true;
            }
        }
    }
    return false;
}

uint8_t giii_ext_candidates(const giii_ext_registry_t *r, uint8_t point, const char *type,
                            giii_ext_handle_t *out, uint8_t max)
{
    uint8_t n = 0;
    giii_ext_handle_t def;
    bool has_def = giii_ext_default(r, type, &def) && r->ext[def.idx].point == point;
    if (has_def && max > 0) {
        out[n++] = def;
    }
    for (int prio = 10; prio >= 0 && n < max; prio--) {
        for (uint16_t k = 0; k < GIII_EXT_MAX && n < max; k++) {
            const giii_ext_t *e = &r->ext[k];
            if (!e->used || e->disabled || e->point != point || e->priority != prio ||
                (has_def && k == def.idx)) {
                continue;
            }
            bool match = false;
            for (uint8_t t = 0; t < e->ntypes && !match; t++) {
                match = type_match(e->types[t], type);
            }
            if (match) {
                out[n++] = (giii_ext_handle_t){k, e->gen};
            }
        }
    }
    return n;
}

giii_err_t giii_ext_set_default(giii_ext_registry_t *r, const char *type, giii_ext_handle_t h)
{
    if (!giii_ext_valid(r, h) || !type_ok(type)) {
        return GIII_ERR_STALE_HANDLE;
    }
    char key[100];
    key_of(&r->ext[h.idx], key);
    uint8_t d = 0;
    while (d < r->prefs.ndefaults && strcmp(r->prefs.defaults[d][0], type) != 0) {
        d++;
    }
    if (d == r->prefs.ndefaults) {
        if (r->prefs.ndefaults >= 8) {
            return GIII_ERR_NO_SPACE;
        }
        r->prefs.ndefaults++;
    }
    (void)snprintf(r->prefs.defaults[d][0], 100, "%s", type);
    (void)snprintf(r->prefs.defaults[d][1], 100, "%s", key);
    save(r);
    return GIII_OK;
}

/* --- the replacement shell
 * ------------------------------------------------------------------------ */

static bool find_key(const giii_ext_registry_t *r, const char *key, giii_ext_handle_t *out)
{
    for (uint16_t k = 0; k < GIII_EXT_MAX; k++) {
        char kk[100];
        if (!r->ext[k].used) {
            continue;
        }
        key_of(&r->ext[k], kk);
        if (strcmp(kk, key) == 0) {
            *out = (giii_ext_handle_t){k, r->ext[k].gen};
            return true;
        }
    }
    return false;
}

giii_err_t giii_ext_launcher_try(giii_ext_registry_t *r, giii_ext_handle_t h, int64_t now_us)
{
    const giii_ext_t *e = giii_ext_get(r, h);
    if (e == NULL || e->point != GIII_EP_LAUNCHER) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (r->safe_mode || e->disabled) {
        return GIII_ERR_UNAVAILABLE;
    }
    key_of(e, r->prefs.launcher_pending);
    r->launcher_try_until = now_us + TRY_US;
    save(r); /* a power cut during the trial: built-in at the next start */
    return GIII_OK;
}

giii_err_t giii_ext_launcher_keep(giii_ext_registry_t *r)
{
    if (!r->prefs.launcher_pending[0]) {
        return GIII_ERR_STATE;
    }
    (void)snprintf(r->prefs.launcher, sizeof(r->prefs.launcher), "%s", r->prefs.launcher_pending);
    r->prefs.launcher_pending[0] = '\0';
    save(r);
    return GIII_OK;
}

void giii_ext_launcher_off(giii_ext_registry_t *r, const char *why)
{
    giii_ext_handle_t h;
    const char *key = r->prefs.launcher_pending[0] ? r->prefs.launcher_pending : r->prefs.launcher;
    if (why != NULL && why[0] && find_key(r, key, &h)) {
        (void)snprintf(r->ext[h.idx].why, sizeof(r->ext[h.idx].why), "%s", why);
    }
    if (r->prefs.launcher_pending[0]) {
        r->prefs.launcher_pending[0] = '\0';
    } else {
        r->prefs.launcher[0] = '\0';
    }
    save(r);
}

bool giii_ext_launcher(const giii_ext_registry_t *r, giii_ext_handle_t *out)
{
    if (r->safe_mode) {
        return false;
    }
    const char *key = r->prefs.launcher_pending[0] ? r->prefs.launcher_pending : r->prefs.launcher;
    return key[0] && find_key(r, key, out) && !r->ext[out->idx].disabled;
}

bool giii_ext_tick(giii_ext_registry_t *r, int64_t now_us)
{
    if (r->prefs.launcher_pending[0] && now_us >= r->launcher_try_until) {
        giii_ext_launcher_off(r, "not kept in time");
        return true;
    }
    return false;
}
