#include "giii/pkg/manifest.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/json.h"

static const char *const TYPES[GIII_PKG_TYPE_COUNT] = {"app",    "theme", "profile",
                                                       "widget", "asset", "extension"};

static const struct {
    const char *name;
    uint32_t bit;
} PERMS[] = {
    {"camera", GIII_PERM_CAMERA},
    {"microphone", GIII_PERM_MICROPHONE},
    {"network", GIII_PERM_NETWORK},
    {"bluetooth", GIII_PERM_BLUETOOTH},
    {"external_bus", GIII_PERM_EXTERNAL_BUS},
    {"background", GIII_PERM_BACKGROUND},
    {"shared_files", GIII_PERM_SHARED_FILES},
    {"hid_output", GIII_PERM_HID_OUTPUT},
    {"experimental", GIII_PERM_EXPERIMENTAL_API},
    {"native", GIII_PERM_NATIVE},
};

const char *giii_pkg_type_name(giii_pkg_type_t t)
{
    return (unsigned)t < GIII_PKG_TYPE_COUNT ? TYPES[t] : "?";
}

#define TRY(expr)                                                                                  \
    do {                                                                                           \
        giii_err_t try_err_ = (expr);                                                              \
        if (try_err_ != GIII_OK) {                                                                 \
            return try_err_;                                                                       \
        }                                                                                          \
    } while (0)

static giii_err_t bad(char *why, size_t len, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static giii_err_t bad(char *why, size_t len, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return GIII_ERR_CORRUPT;
}

giii_err_t giii_semver_parse(const char *s, giii_semver_t *out)
{
    memset(out, 0, sizeof(*out));
    unsigned long parts[3];
    const char *p = s;
    for (int i = 0; i < 3; i++) {
        if (*p < '0' || *p > '9' || (*p == '0' && p[1] >= '0' && p[1] <= '9')) {
            return GIII_ERR_INVALID_ARG;
        }
        char *end;
        parts[i] = strtoul(p, &end, 10);
        if (parts[i] > 0xfffe) {
            return GIII_ERR_INVALID_ARG;
        }
        p = end;
        if (i < 2) {
            if (*p != '.') {
                return GIII_ERR_INVALID_ARG;
            }
            p++;
        }
    }
    if (*p == '-') {
        out->prerelease = true;
        if (p[1] == '\0') {
            return GIII_ERR_INVALID_ARG;
        }
    } else if (*p != '\0') {
        return GIII_ERR_INVALID_ARG;
    }
    out->major = (uint16_t)parts[0];
    out->minor = (uint16_t)parts[1];
    out->patch = (uint16_t)parts[2];
    return GIII_OK;
}

int giii_semver_cmp(const giii_semver_t *a, const giii_semver_t *b)
{
    if (a->major != b->major) {
        return a->major < b->major ? -1 : 1;
    }
    if (a->minor != b->minor) {
        return a->minor < b->minor ? -1 : 1;
    }
    if (a->patch != b->patch) {
        return a->patch < b->patch ? -1 : 1;
    }
    if (a->prerelease != b->prerelease) {
        return a->prerelease ? -1 : 1; /* 1.0.0-rc < 1.0.0 */
    }
    return 0;
}

uint32_t giii_semver_sdk(const giii_semver_t *v)
{
    return ((uint32_t)(v->major & 0xff) << 16) | ((uint32_t)(v->minor & 0xff) << 8) |
           (uint32_t)(v->patch & 0xff);
}

static giii_err_t get_str(const giii_json_t *j, int obj, const char *key, char *out, size_t cap,
                          bool required, char *why, size_t len)
{
    int t = giii_json_find(j, obj, key);
    if (t < 0) {
        out[0] = '\0';
        return required ? bad(why, len, "manifest: missing %s", key) : GIII_OK;
    }
    giii_err_t err = giii_json_str(j, t, out, cap);
    if (err != GIII_OK) {
        return bad(why, len, "manifest: %s must be a string of at most %u bytes", key,
                   (unsigned)(cap - 1));
    }
    return GIII_OK;
}

static giii_err_t get_list(const giii_json_t *j, int obj, const char *key, char (*out)[32],
                           uint8_t max, uint8_t *count, char *why, size_t len)
{
    *count = 0;
    int arr = giii_json_find(j, obj, key);
    if (arr < 0) {
        return GIII_OK;
    }
    if (j->toks[arr].type != GIII_JSON_ARRAY || j->toks[arr].count > max) {
        return bad(why, len, "manifest: %s must be an array of at most %u strings", key,
                   (unsigned)max);
    }
    for (uint32_t i = 0; i < j->toks[arr].count; i++) {
        int t = giii_json_index(j, arr, i);
        if (giii_json_str(j, t, out[i], 32) != GIII_OK || out[i][0] == '\0') {
            return bad(why, len, "manifest: %s[%u] is not a short string", key, (unsigned)i);
        }
        for (char *c = out[i]; *c; c++) {
            if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '.' ||
                  (strcmp(key, "features") == 0 && *c == '@'))) {
                return bad(why, len, "manifest: %s[%u] has invalid characters", key, (unsigned)i);
            }
        }
        for (uint32_t k = 0; k < i; k++) {
            if (strcmp(out[k], out[i]) == 0) {
                return bad(why, len, "manifest: %s has duplicates", key);
            }
        }
    }
    *count = (uint8_t)j->toks[arr].count;
    return GIII_OK;
}

static bool valid_id(const char *id)
{
    /* ^[a-z][a-z0-9-]*(\.[a-z0-9][a-z0-9-]*){2,}$ */
    int dots = 0;
    if (!(id[0] >= 'a' && id[0] <= 'z')) {
        return false;
    }
    for (const char *c = id; *c; c++) {
        if (*c == '.') {
            if (c[1] == '\0' || c[1] == '.' || c[1] == '-') {
                return false;
            }
            dots++;
        } else if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-')) {
            return false;
        }
    }
    return dots >= 2;
}

/* A file inside the package: relative, no "..", portable characters, a .bmp. */
static bool icon_path_ok(const char *p)
{
    size_t n = strlen(p);
    if (n < 5 || strcmp(p + n - 4, ".bmp") != 0 || p[0] == '/' || strstr(p, "..") != NULL ||
        strstr(p, "//") != NULL) {
        return false;
    }
    for (; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
              *p == '.' || *p == '_' || *p == '-' || *p == '/')) {
            return false;
        }
    }
    return true;
}

static giii_err_t parse_with(const char *json, size_t len, giii_manifest_t *m, char *why,
                             size_t why_len, giii_json_tok_t *toks)
{
    memset(m, 0, sizeof(*m));
    giii_json_t j;
    giii_err_t err = giii_json_parse(&j, json, len, toks, 256, 8);
    if (err != GIII_OK) {
        return bad(why, why_len, "manifest is not valid JSON (byte %u)", (unsigned)j.error_at);
    }
    if (toks[0].type != GIII_JSON_OBJECT) {
        return bad(why, why_len, "manifest must be a JSON object");
    }
    uint32_t mv = 0;
    if (giii_json_u32(&j, giii_json_find(&j, 0, "manifest_version"), &mv) != GIII_OK || mv != 1) {
        return bad(why, why_len, "unsupported manifest_version");
    }
    char tmp[32];
    TRY(get_str(&j, 0, "id", m->id, sizeof(m->id), true, why, why_len));
    TRY(get_str(&j, 0, "type", tmp, sizeof(tmp), true, why, why_len));
    TRY(get_str(&j, 0, "version", m->version_str, sizeof(m->version_str), true, why, why_len));
    TRY(get_str(&j, 0, "publisher", m->publisher, sizeof(m->publisher), true, why, why_len));
    TRY(get_str(&j, 0, "runtime", m->runtime, sizeof(m->runtime), false, why, why_len));
    TRY(get_str(&j, 0, "entry", m->entry, sizeof(m->entry), false, why, why_len));
    TRY(get_str(&j, 0, "icon", m->icon, sizeof(m->icon), false, why, why_len));
    if (m->icon[0] && !icon_path_ok(m->icon)) {
        return bad(why, why_len, "manifest: icon must be a .bmp path inside the package");
    }
    if (!valid_id(m->id)) {
        return bad(why, why_len, "manifest: invalid id %s", m->id);
    }
    m->type = GIII_PKG_TYPE_COUNT;
    for (int t = 0; t < GIII_PKG_TYPE_COUNT; t++) {
        if (strcmp(tmp, TYPES[t]) == 0) {
            m->type = (uint8_t)t;
        }
    }
    if (m->type == GIII_PKG_TYPE_COUNT) {
        return bad(why, why_len, "manifest: unknown type %s", tmp);
    }
    if (giii_semver_parse(m->version_str, &m->version) != GIII_OK) {
        return bad(why, why_len, "manifest: version %s is not semver", m->version_str);
    }
    int name = giii_json_find(&j, 0, "name");
    TRY(get_str(&j, name, "en", m->name_en, sizeof(m->name_en), true, why, why_len));
    int about = giii_json_find(&j, 0, "description");
    if (about >= 0) {
        if (toks[about].type != GIII_JSON_OBJECT) {
            return bad(why, why_len, "manifest: description must be an object of languages");
        }
        TRY(get_str(&j, about, "en", m->description_en, sizeof(m->description_en), true, why,
                    why_len));
        TRY(get_str(&j, about, "ja", m->description_ja, sizeof(m->description_ja), false, why,
                    why_len));
    }
    int sdk = giii_json_find(&j, 0, "sdk");
    TRY(get_str(&j, sdk, "min", tmp, sizeof(tmp), true, why, why_len));
    if (giii_semver_parse(tmp, &m->sdk_min) != GIII_OK) {
        return bad(why, why_len, "manifest: sdk.min is not semver");
    }
    TRY(get_str(&j, sdk, "exact", tmp, sizeof(tmp), false, why, why_len));
    m->has_sdk_exact = tmp[0] != '\0';
    if (m->has_sdk_exact && giii_semver_parse(tmp, &m->sdk_exact) != GIII_OK) {
        return bad(why, why_len, "manifest: sdk.exact is not semver");
    }
    TRY(get_list(&j, sdk, "features", m->sdk_features, GIII_MANIFEST_MAX_FEATURES,
                 &m->sdk_feature_count, why, why_len));
    for (uint8_t i = 0; i < m->sdk_feature_count; i++) {
        char *feature = m->sdk_features[i];
        char *at = strchr(feature, '@');
        if (feature[0] < 'a' || feature[0] > 'z' || at == NULL || at[1] < '1' || at[1] > '9' ||
            strlen(at + 1) > 5) {
            return bad(why, why_len, "manifest: invalid sdk feature revision %s", feature);
        }
        for (char *c = at + 1; *c; c++) {
            if (*c < '0' || *c > '9') {
                return bad(why, why_len, "manifest: invalid sdk feature revision %s", feature);
            }
        }
        for (uint8_t k = 0; k < i; k++) {
            if ((size_t)(at - feature) == strcspn(m->sdk_features[k], "@") &&
                strncmp(feature, m->sdk_features[k], (size_t)(at - feature)) == 0) {
                return bad(why, why_len, "manifest: duplicate sdk feature %s", feature);
            }
        }
    }
    bool code =
        m->type == GIII_PKG_APP || m->type == GIII_PKG_WIDGET || m->type == GIII_PKG_EXTENSION;
    if (code && (m->runtime[0] == '\0' || m->entry[0] == '\0')) {
        return bad(why, why_len, "manifest: %s packages need runtime and entry",
                   giii_pkg_type_name(m->type));
    }
    if (!code && (m->runtime[0] != '\0' || m->entry[0] != '\0')) {
        return bad(why, why_len, "manifest: declarative packages cannot contain code");
    }
    char perms[16][32];
    uint8_t nperm = 0;
    TRY(get_list(&j, 0, "permissions", perms, 16, &nperm, why, why_len));
    for (uint8_t i = 0; i < nperm; i++) {
        uint32_t bit = 0;
        for (size_t k = 0; k < sizeof(PERMS) / sizeof(PERMS[0]); k++) {
            if (strcmp(perms[i], PERMS[k].name) == 0) {
                bit = PERMS[k].bit;
            }
        }
        if (bit == 0) {
            return bad(why, why_len, "manifest: unknown permission %s", perms[i]);
        }
        m->permissions |= bit;
    }
    TRY(get_list(&j, 0, "required_features", m->required, GIII_MANIFEST_MAX_FEATURES,
                 &m->required_count, why, why_len));
    TRY(get_list(&j, 0, "optional_features", m->optional, GIII_MANIFEST_MAX_FEATURES,
                 &m->optional_count, why, why_len));
    TRY(get_list(&j, 0, "intents", m->intents, GIII_MANIFEST_MAX_INTENTS, &m->intent_count, why,
                 why_len));
    int res = giii_json_find(&j, 0, "resources");
    if (res >= 0) {
        int t = giii_json_find(&j, res, "memory_min");
        if (t >= 0 && giii_json_u32(&j, t, &m->memory_min) != GIII_OK) {
            return bad(why, why_len, "manifest: resources.memory_min must be an integer");
        }
        t = giii_json_find(&j, res, "memory_request");
        if (t >= 0 && giii_json_u32(&j, t, &m->memory_request) != GIII_OK) {
            return bad(why, why_len, "manifest: resources.memory_request must be an integer");
        }
    }
    int bg = giii_json_find(&j, 0, "background");
    if (bg >= 0 && giii_json_bool(&j, bg, &m->background) != GIII_OK) {
        return bad(why, why_len, "manifest: background must be a boolean");
    }
    int deps = giii_json_find(&j, 0, "dependencies");
    if (deps >= 0) {
        if (toks[deps].type != GIII_JSON_ARRAY || toks[deps].count > GIII_MANIFEST_MAX_DEPS) {
            return bad(why, why_len, "manifest: too many dependencies");
        }
        for (uint32_t i = 0; i < toks[deps].count; i++) {
            int d = giii_json_index(&j, deps, i);
            giii_dep_t *dep = &m->deps[i];
            char v[32];
            TRY(get_str(&j, d, "id", dep->id, sizeof(dep->id), true, why, why_len));
            TRY(get_str(&j, d, "publisher_key", dep->publisher_key, sizeof(dep->publisher_key),
                        false, why, why_len));
            TRY(get_str(&j, d, "min", v, sizeof(v), true, why, why_len));
            if (!valid_id(dep->id) || giii_semver_parse(v, &dep->min) != GIII_OK) {
                return bad(why, why_len, "manifest: dependency %u is invalid", (unsigned)i);
            }
            if (strcmp(dep->id, m->id) == 0) {
                return bad(why, why_len, "manifest: a package cannot depend on itself");
            }
            dep->below.major = 0xffff;
            if (giii_json_find(&j, d, "below") >= 0) {
                TRY(get_str(&j, d, "below", v, sizeof(v), true, why, why_len));
                if (giii_semver_parse(v, &dep->below) != GIII_OK ||
                    giii_semver_cmp(&dep->below, &dep->min) <= 0) {
                    return bad(why, why_len, "manifest: dependency %u has an empty range",
                               (unsigned)i);
                }
            }
        }
        m->dep_count = (uint8_t)toks[deps].count;
    }
    return GIII_OK;
}

giii_err_t giii_manifest_parse(const char *json, size_t len, giii_manifest_t *m, char *why,
                               size_t why_len)
{
    /* 5 KB of tokens: heap for the duration of the parse, not static RAM */
    giii_json_tok_t *toks = malloc(sizeof(*toks) * 256);
    if (toks == NULL) {
        memset(m, 0, sizeof(*m));
        (void)bad(why, why_len, "out of memory");
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = parse_with(json, len, m, why, why_len, toks);
    free(toks);
    return err;
}
