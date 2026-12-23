#include "giii/settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/json.h"

#define STATE_SLOT "settings"
#define STATE_SCHEMA 1
#define STATE_MAGIC 0x53455431u /* "SET1" */
#define MAX_TOKS 320

/* Namespaces no profile may touch, whatever the registry says (#24). */
static const char *const PROTECTED[] = {"perm.",         "permission", "trust.",   "security.",
                                        "efuse.",        "charge.",    "charger.", "system.",
                                        "factory_reset", "secure_boot"};

typedef struct {
    uint32_t magic;
    giii_set_state_t st;
    giii_set_state_t before;
    bool have_before;
    bool trial;
} persisted_t;

/* --- registry ------------------------------------------------------------------------------- */

void giii_settings_init(giii_settings_t *s, const giii_set_env_t *env, giii_saves_t *store)
{
    memset(s, 0, sizeof(*s));
    if (env != NULL) {
        s->env = *env;
    }
    s->store = store;
}

int giii_settings_find(const giii_settings_t *s, const char *key)
{
    for (uint16_t i = 0; i < s->ndesc; i++) {
        if (strcmp(s->desc[i].key, key) == 0) {
            return i;
        }
    }
    return -1;
}

giii_err_t giii_settings_register(giii_settings_t *s, const giii_set_desc_t *d)
{
    if (d->key[0] == '\0' || d->type < GIII_SET_BOOL || d->type > GIII_SET_LIST) {
        return GIII_ERR_INVALID_ARG;
    }
    if (giii_settings_find(s, d->key) >= 0) {
        return GIII_ERR_EXISTS;
    }
    if (s->ndesc >= GIII_SET_MAX) {
        return GIII_ERR_NO_SPACE;
    }
    giii_set_desc_t *n = &s->desc[s->ndesc];
    *n = *d;
    if (n->schema == 0) {
        n->schema = 1;
    }
    if (n->type == GIII_SET_ENUM && n->names == NULL) {
        for (uint8_t i = 0; i < n->nnames && i < 8; i++) {
            n->name_ptrs[i] = n->enum_names[i];
        }
        n->names = n->name_ptrs; /* points into the registry's own copy */
    }
    if (n->type == GIII_SET_ENUM && (n->nnames == 0 || n->def < 0 || n->def >= n->nnames)) {
        return GIII_ERR_INVALID_ARG;
    }
    s->ndesc++;
    return GIII_OK;
}

static bool is_protected(const char *key)
{
    for (size_t i = 0; i < sizeof(PROTECTED) / sizeof(PROTECTED[0]); i++) {
        if (strncmp(key, PROTECTED[i], strlen(PROTECTED[i])) == 0) {
            return true;
        }
    }
    return false;
}

/* --- values ---------------------------------------------------------------------------------- */

static void default_of(const giii_set_desc_t *d, giii_set_val_t *v)
{
    memset(v, 0, sizeof(*v));
    v->i = d->def;
    (void)snprintf(v->s, sizeof(v->s), "%s", d->def_str);
}

/* list helpers: comma-separated ids */
static int list_split(const char *s, char items[GIII_SET_LIST_MAX][65])
{
    int n = 0;
    const char *p = s;
    while (*p && n < GIII_SET_LIST_MAX) {
        const char *e = strchr(p, ',');
        size_t len = e != NULL ? (size_t)(e - p) : strlen(p);
        if (len > 0 && len < 65) {
            memcpy(items[n], p, len);
            items[n][len] = '\0';
            n++;
        }
        p = e != NULL ? e + 1 : p + len;
    }
    return n;
}

static void list_join(char items[GIII_SET_LIST_MAX][65], int n, char *out, size_t cap)
{
    size_t at = 0;
    out[0] = '\0';
    for (int i = 0; i < n; i++) {
        int w = snprintf(out + at, cap - at, "%s%s", i ? "," : "", items[i]);
        if (w < 0 || (size_t)w >= cap - at) {
            break;
        }
        at += (size_t)w;
    }
}

static void apply_item(const giii_set_desc_t *d, const giii_set_item_t *it, giii_set_val_t *v)
{
    if (d->type != GIII_SET_LIST || it->op == GIII_SET_OP_SET) {
        *v = it->v;
        return;
    }
    char cur[GIII_SET_LIST_MAX][65], chg[GIII_SET_LIST_MAX][65];
    int n = list_split(v->s, cur), m = list_split(it->v.s, chg);
    for (int k = 0; k < m; k++) {
        int at = -1;
        for (int i = 0; i < n; i++) {
            if (strcmp(cur[i], chg[k]) == 0) {
                at = i;
            }
        }
        if (it->op == GIII_SET_OP_ADD && at < 0 && n < GIII_SET_LIST_MAX) {
            (void)snprintf(cur[n++], 65, "%.64s", chg[k]);
        } else if (it->op == GIII_SET_OP_REMOVE && at >= 0) {
            memmove(&cur[at], &cur[at + 1], sizeof(cur[0]) * (size_t)(n - at - 1));
            n--;
        }
    }
    list_join(cur, n, v->s, sizeof(v->s));
}

static void fold_items(const giii_set_desc_t *d, const giii_set_item_t *items, size_t n,
                       giii_set_val_t *v, bool *touched)
{
    for (size_t i = 0; i < n; i++) {
        if (strcmp(items[i].key, d->key) == 0) {
            apply_item(d, &items[i], v);
            *touched = true;
        }
    }
}

/* The layers in order; `extra` is a profile enabled on top (plans). */
static void effective(const giii_settings_t *s, int idx, const giii_set_profile_t *extra,
                      giii_set_val_t *v, uint8_t *layer)
{
    const giii_set_desc_t *d = &s->desc[idx];
    default_of(d, v);
    uint8_t l = GIII_SL_DEFAULT;
    bool t = false;
    for (uint8_t p = 0; p < s->st.nactive; p++) {
        if (extra != NULL && strcmp(s->prof[p].id, extra->id) == 0) {
            continue; /* re-enabling: the new version takes the old one's place */
        }
        t = false;
        fold_items(d, s->prof[p].items, s->prof[p].n, v, &t);
        l = t ? GIII_SL_PROFILE : l;
    }
    if (extra != NULL) {
        t = false;
        fold_items(d, extra->items, extra->n, v, &t);
        l = t ? GIII_SL_PROFILE : l;
    }
    t = false;
    fold_items(d, s->st.user, s->st.nuser, v, &t);
    l = t ? GIII_SL_USER : l;
    t = false;
    fold_items(d, s->session, s->nsession, v, &t);
    l = t ? GIII_SL_SESSION : l;
    if (layer != NULL) {
        *layer = l;
    }
}

giii_err_t giii_settings_get(const giii_settings_t *s, const char *key, giii_set_val_t *out,
                             uint8_t *layer)
{
    int i = giii_settings_find(s, key);
    if (i < 0) {
        return GIII_ERR_NOT_FOUND;
    }
    effective(s, i, NULL, out, layer);
    return GIII_OK;
}

int32_t giii_settings_int(const giii_settings_t *s, const char *key)
{
    giii_set_val_t v;
    return giii_settings_get(s, key, &v, NULL) == GIII_OK ? v.i : 0;
}

void giii_settings_format(const giii_set_desc_t *d, const giii_set_val_t *v, char *out, size_t cap)
{
    switch (d->type) {
    case GIII_SET_BOOL:
        (void)snprintf(out, cap, "%s", v->i ? "true" : "false");
        break;
    case GIII_SET_INT:
        (void)snprintf(out, cap, "%ld", (long)v->i);
        break;
    case GIII_SET_ENUM:
        (void)snprintf(out, cap, "%s",
                       v->i >= 0 && v->i < d->nnames && d->names != NULL ? d->names[v->i] : "?");
        break;
    default:
        (void)snprintf(out, cap, "%s", v->s);
        break;
    }
}

static bool id_ok(const char *s)
{
    if (*s == '\0' || strlen(s) > 64) {
        return false;
    }
    for (; *s; s++) {
        char c = *s;
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
              c == '_')) {
            return false;
        }
    }
    return true;
}

giii_err_t giii_settings_parse_value(const giii_set_desc_t *d, const char *text,
                                     giii_set_val_t *out, char *why, size_t why_len)
{
    memset(out, 0, sizeof(*out));
    switch (d->type) {
    case GIII_SET_BOOL:
        if (strcmp(text, "true") != 0 && strcmp(text, "false") != 0) {
            (void)snprintf(why, why_len, "%s must be true or false", d->key);
            return GIII_ERR_INVALID_ARG;
        }
        out->i = text[0] == 't';
        return GIII_OK;
    case GIII_SET_INT: {
        char *end = NULL;
        long v = strtol(text, &end, 10);
        if (end == text || *end != '\0' || v < d->min || v > d->max) {
            (void)snprintf(why, why_len, "%s must be %ld..%ld", d->key, (long)d->min, (long)d->max);
            return GIII_ERR_INVALID_ARG;
        }
        out->i = (int32_t)v;
        return GIII_OK;
    }
    case GIII_SET_ENUM:
        for (uint8_t i = 0; i < d->nnames; i++) {
            if (strcmp(d->names[i], text) == 0) {
                out->i = i;
                return GIII_OK;
            }
        }
        (void)snprintf(why, why_len, "%s has no value \"%.24s\"", d->key, text);
        return GIII_ERR_INVALID_ARG;
    case GIII_SET_STRING:
        if (strlen(text) >= sizeof(out->s) ||
            ((d->flags & GIII_SETF_PACKAGE) && text[0] && !id_ok(text))) {
            (void)snprintf(why, why_len, "%s is too long or not a package id", d->key);
            return GIII_ERR_INVALID_ARG;
        }
        (void)snprintf(out->s, sizeof(out->s), "%s", text);
        return GIII_OK;
    default: { /* list */
        char items[GIII_SET_LIST_MAX][65];
        int n = list_split(text, items);
        size_t commas = 0;
        for (const char *p = text; *p; p++) {
            commas += *p == ',';
        }
        if (strlen(text) >= sizeof(out->s) || (text[0] && (size_t)n != commas + 1)) {
            (void)snprintf(why, why_len, "%s takes up to %d ids", d->key, GIII_SET_LIST_MAX);
            return GIII_ERR_INVALID_ARG;
        }
        for (int i = 0; i < n; i++) {
            if (!id_ok(items[i])) {
                (void)snprintf(why, why_len, "%s: \"%.24s\" is not a package id", d->key, items[i]);
                return GIII_ERR_INVALID_ARG;
            }
        }
        (void)snprintf(out->s, sizeof(out->s), "%s", text);
        return GIII_OK;
    }
    }
}

static giii_err_t put(giii_set_item_t *items, uint8_t *n, uint8_t cap, const char *key, uint8_t op,
                      const giii_set_val_t *v)
{
    for (uint8_t i = 0; i < *n; i++) {
        if (strcmp(items[i].key, key) == 0) {
            items[i].op = op;
            items[i].v = *v;
            return GIII_OK;
        }
    }
    if (*n >= cap) {
        return GIII_ERR_NO_SPACE;
    }
    giii_set_item_t *it = &items[(*n)++];
    (void)snprintf(it->key, sizeof(it->key), "%s", key);
    it->op = op;
    it->v = *v;
    return GIII_OK;
}

giii_err_t giii_settings_set_user(giii_settings_t *s, const char *key, const giii_set_val_t *v,
                                  char *why, size_t why_len)
{
    int i = giii_settings_find(s, key);
    if (i < 0) {
        (void)snprintf(why, why_len, "no setting %s", key);
        return GIII_ERR_NOT_FOUND;
    }
    char text[GIII_SET_VAL_MAX + 16];
    giii_set_val_t chk;
    giii_settings_format(&s->desc[i], v, text, sizeof(text));
    giii_err_t e = giii_settings_parse_value(&s->desc[i], text, &chk, why, why_len);
    if (e != GIII_OK) {
        return e;
    }
    e = put(s->st.user, &s->st.nuser, GIII_SET_USER_ITEMS, key, GIII_SET_OP_SET, &chk);
    if (e == GIII_OK) {
        s->generation++;
        e = giii_settings_save(s);
    }
    return e;
}

giii_err_t giii_settings_clear_user(giii_settings_t *s, const char *key)
{
    for (uint8_t i = 0; i < s->st.nuser; i++) {
        if (strcmp(s->st.user[i].key, key) == 0) {
            memmove(&s->st.user[i], &s->st.user[i + 1],
                    sizeof(s->st.user[0]) * (size_t)(s->st.nuser - i - 1));
            s->st.nuser--;
            s->generation++;
            return giii_settings_save(s);
        }
    }
    return GIII_ERR_NOT_FOUND;
}

giii_err_t giii_settings_set_session(giii_settings_t *s, const char *key, const giii_set_val_t *v)
{
    if (giii_settings_find(s, key) < 0) {
        return GIII_ERR_NOT_FOUND;
    }
    s->generation++;
    return put(s->session, &s->nsession, GIII_SET_SESSION_ITEMS, key, GIII_SET_OP_SET, v);
}

/* --- profiles -----------------------------------------------------------------------------------
 */

typedef struct {
    giii_json_t j;
    char *why;
    size_t why_len;
} pctx_t;

static void skip(giii_set_profile_t *p, const char *key, uint8_t status, const char *detail)
{
    if (p->nskipped < sizeof(p->skipped) / sizeof(p->skipped[0])) {
        giii_set_skip_t *k = &p->skipped[p->nskipped++];
        (void)snprintf(k->key, sizeof(k->key), "%s", key);
        k->status = status;
        (void)snprintf(k->detail, sizeof(k->detail), "%.47s", detail);
    }
}

/* One JSON value as the text giii_settings_parse_value takes. Arrays join with commas. */
static bool value_text(pctx_t *c, int tok, char *out, size_t cap)
{
    const giii_json_tok_t *t = &c->j.toks[tok];
    switch (t->type) {
    case GIII_JSON_TRUE:
        (void)snprintf(out, cap, "true");
        return true;
    case GIII_JSON_FALSE:
        (void)snprintf(out, cap, "false");
        return true;
    case GIII_JSON_NUMBER: {
        size_t n = t->end - t->start;
        if (n >= cap) {
            return false;
        }
        memcpy(out, c->j.text + t->start, n);
        out[n] = '\0';
        return true;
    }
    case GIII_JSON_STRING:
        return giii_json_str(&c->j, tok, out, cap) == GIII_OK && strchr(out, ',') == NULL;
    case GIII_JSON_ARRAY: {
        size_t at = 0;
        out[0] = '\0';
        for (uint32_t i = 0; i < t->count; i++) {
            int e = giii_json_index(&c->j, tok, i);
            char one[72];
            if (c->j.toks[e].type != GIII_JSON_STRING ||
                giii_json_str(&c->j, e, one, sizeof(one)) != GIII_OK || strchr(one, ',') != NULL) {
                return false;
            }
            int w = snprintf(out + at, cap - at, "%s%s", i ? "," : "", one);
            if (w < 0 || (size_t)w >= cap - at) {
                return false;
            }
            at += (size_t)w;
        }
        return true;
    }
    default:
        return false;
    }
}

static const struct {
    const char *old, *key;
} LEGACY[] = {{"brightness", "display.brightness"},
              {"volume", "sound.volume"},
              {"muted", "sound.muted"},
              {"theme", "shell.theme"},
              {"large_text", "display.large_text"},
              {"left_handed", "input.left_handed"}};

static giii_err_t one_setting(const giii_settings_t *s, pctx_t *c, const char *key, int vtok,
                              uint16_t schema, giii_set_profile_t *p)
{
    if (is_protected(key)) {
        (void)snprintf(c->why, c->why_len,
                       "%s: a profile cannot change permissions, trust, security, the charger "
                       "or reset the device",
                       key);
        return GIII_ERR_DENIED;
    }
    int idx = giii_settings_find(s, key);
    if (idx < 0) {
        skip(p, key, GIII_PLAN_UNKNOWN, "this OS has no such setting");
        return GIII_OK;
    }
    const giii_set_desc_t *d = &s->desc[idx];
    if (schema == 0) {
        schema = d->schema; /* not stated: written for this OS's meaning */
    }
    if (d->flags & GIII_SETF_SECRET) {
        (void)snprintf(c->why, c->why_len,
                       "%s is secret: a profile cannot carry it (export it never does)", key);
        return GIII_ERR_DENIED;
    }
    if (d->flags & GIII_SETF_DEVICE_LOCAL) {
        skip(p, key, GIII_PLAN_NOT_PORTABLE, "belongs to one device only");
        return GIII_OK;
    }
    if (d->feature[0] && s->env.has_feature != NULL &&
        !s->env.has_feature(s->env.ctx, d->feature)) {
        skip(p, key, GIII_PLAN_NO_FEATURE, d->feature);
        return GIII_OK;
    }
    if (schema > d->schema) {
        skip(p, key, GIII_PLAN_NEWER, "written for a newer OS");
        return GIII_OK;
    }
    uint8_t op = GIII_SET_OP_SET;
    int vt = vtok;
    if (c->j.toks[vtok].type == GIII_JSON_OBJECT) { /* {"add": [...]} etc. for lists */
        static const char *const OPS[] = {"set", "add", "remove"};
        if (c->j.toks[vtok].count != 1 || d->type != GIII_SET_LIST) {
            skip(p, key, GIII_PLAN_INVALID, "only lists take set / add / remove");
            return GIII_OK;
        }
        vt = -1;
        for (int k = 0; k < 3 && vt < 0; k++) {
            vt = giii_json_find(&c->j, vtok, OPS[k]);
            op = (uint8_t)k;
        }
        if (vt < 0) {
            skip(p, key, GIII_PLAN_INVALID, "use set, add or remove");
            return GIII_OK;
        }
    }
    char text[GIII_SET_VAL_MAX];
    giii_set_val_t v;
    char why[96];
    if (!value_text(c, vt, text, sizeof(text)) ||
        ((d->type == GIII_SET_LIST) != (c->j.toks[vt].type == GIII_JSON_ARRAY))) {
        skip(p, key, GIII_PLAN_INVALID, "wrong type");
        return GIII_OK;
    }
    bool migrated = false;
    if (schema < d->schema && d->type == GIII_SET_INT && d->migrate != NULL) {
        char *end = NULL;
        long raw = strtol(text, &end, 10);
        (void)snprintf(text, sizeof(text), "%ld", (long)d->migrate(schema, (int32_t)raw));
        migrated = true;
    } else if (schema < d->schema) {
        migrated = true; /* the meaning did not change for this type */
    }
    if (giii_settings_parse_value(d, text, &v, why, sizeof(why)) != GIII_OK) {
        skip(p, key, GIII_PLAN_INVALID, why);
        return GIII_OK;
    }
    if ((d->flags & GIII_SETF_PACKAGE) && s->env.has_package != NULL && op != GIII_SET_OP_REMOVE) {
        char items[GIII_SET_LIST_MAX][65];
        int n = d->type == GIII_SET_LIST ? list_split(v.s, items) : (v.s[0] ? 1 : 0);
        if (d->type != GIII_SET_LIST && n == 1) {
            (void)snprintf(items[0], sizeof(items[0]), "%.64s", v.s);
        }
        for (int i = 0; i < n; i++) {
            if (!s->env.has_package(s->env.ctx, items[i], d->pkg_type)) {
                skip(p, key, GIII_PLAN_MISSING_PKG, items[i]);
                return GIII_OK;
            }
        }
    }
    if (p->n >= GIII_SET_PROFILE_ITEMS) {
        (void)snprintf(c->why, c->why_len, "more than %d settings", GIII_SET_PROFILE_ITEMS);
        return GIII_ERR_NO_SPACE;
    }
    p->migrated[p->n] = migrated;
    giii_set_item_t *it = &p->items[p->n++];
    (void)snprintf(it->key, sizeof(it->key), "%s", key);
    it->op = op;
    it->v = v;
    return GIII_OK;
}

giii_err_t giii_settings_parse_profile(const giii_settings_t *s, const char *id, const char *json,
                                       size_t len, giii_set_profile_t *out, char *why,
                                       size_t why_len)
{
    memset(out, 0, sizeof(*out));
    (void)snprintf(out->id, sizeof(out->id), "%s", id);
    if (len > GIII_SET_PROFILE_JSON_MAX) {
        (void)snprintf(why, why_len, "profile.json is over %d bytes", GIII_SET_PROFILE_JSON_MAX);
        return GIII_ERR_NO_SPACE;
    }
    giii_json_tok_t *toks = malloc(sizeof(giii_json_tok_t) * MAX_TOKS);
    if (toks == NULL) {
        return GIII_ERR_NO_MEM;
    }
    pctx_t c = {.why = why, .why_len = why_len};
    giii_err_t err = GIII_OK;
    if (giii_json_parse(&c.j, json, len, toks, MAX_TOKS, 4) != GIII_OK ||
        toks[0].type != GIII_JSON_OBJECT) {
        (void)snprintf(why, why_len, "profile.json is not a valid JSON object");
        err = GIII_ERR_CORRUPT;
        goto out;
    }
    int sch = giii_json_find(&c.j, 0, "schema");
    if (sch < 0) {
        /* before #24 a profile was a flat settings.json ({"brightness": 40}) */
        int t = 1;
        for (uint32_t k = 0; k < toks[0].count && err == GIII_OK; k++) {
            char key[48] = "";
            (void)giii_json_str(&c.j, t, key, sizeof(key));
            const char *mapped = NULL;
            for (size_t m = 0; m < sizeof(LEGACY) / sizeof(LEGACY[0]); m++) {
                mapped = strcmp(LEGACY[m].old, key) == 0 ? LEGACY[m].key : mapped;
            }
            if (mapped != NULL) {
                err = one_setting(s, &c, mapped, t + 1, 1, out);
            } else if (key[0] != '$') {
                skip(out, key, GIII_PLAN_UNKNOWN, "not a setting of the old format");
            }
            t = (int)toks[t + 1].next;
        }
        goto out;
    }
    uint32_t schema = 0;
    if (giii_json_u32(&c.j, sch, &schema) != GIII_OK || schema < 1 || schema > GIII_SET_SCHEMA) {
        (void)snprintf(why, why_len, "profile.json schema %u is not one this OS reads (1)",
                       (unsigned)schema);
        err = GIII_ERR_INCOMPATIBLE;
        goto out;
    }
    int t = 1;
    for (uint32_t k = 0; k < toks[0].count; k++) {
        if (!giii_json_eq(&c.j, t, "schema") && !giii_json_eq(&c.j, t, "settings") &&
            !giii_json_eq(&c.j, t, "schemas") && !giii_json_eq(&c.j, t, "$comment")) {
            char key[48] = "";
            (void)giii_json_str(&c.j, t, key, sizeof(key));
            (void)snprintf(why, why_len,
                           "profile.json: unknown key %s (profiles hold settings "
                           "only)",
                           key);
            err = GIII_ERR_INVALID_ARG;
            goto out;
        }
        t = (int)toks[t + 1].next;
    }
    int set = giii_json_find(&c.j, 0, "settings");
    int schemas = giii_json_find(&c.j, 0, "schemas");
    if (set < 0 || toks[set].type != GIII_JSON_OBJECT ||
        (schemas >= 0 && toks[schemas].type != GIII_JSON_OBJECT)) {
        (void)snprintf(why, why_len, "profile.json needs a \"settings\" object");
        err = GIII_ERR_INVALID_ARG;
        goto out;
    }
    t = set + 1;
    for (uint32_t k = 0; k < toks[set].count && err == GIII_OK; k++) {
        char key[GIII_SET_KEY_MAX] = "";
        if (giii_json_str(&c.j, t, key, sizeof(key)) != GIII_OK) {
            (void)snprintf(why, why_len, "a setting name is over %d bytes", GIII_SET_KEY_MAX - 1);
            err = GIII_ERR_INVALID_ARG;
            break;
        }
        uint32_t ks = 0;
        int kt = schemas >= 0 ? giii_json_find(&c.j, schemas, key) : -1;
        if (kt >= 0 && (giii_json_u32(&c.j, kt, &ks) != GIII_OK || ks == 0 || ks > 0xFFFF)) {
            ks = 0xFFFF;
        }
        err = one_setting(s, &c, key, t + 1, (uint16_t)ks, out);
        t = (int)toks[t + 1].next;
    }
out:
    free(toks);
    return err;
}

static bool needs_preview(const giii_set_desc_t *d, const giii_set_val_t *to)
{
    if (d->flags & GIII_SETF_PREVIEW) {
        return true;
    }
    /* a very dim screen can hide the way back */
    return strcmp(d->key, "display.brightness") == 0 && to->i < 20;
}

static const char *label_of(const giii_set_desc_t *d)
{
    return d->label_ja[0] ? d->label_ja : d->key;
}

void giii_settings_plan(const giii_settings_t *s, const giii_set_profile_t *p, giii_plan_t *out)
{
    memset(out, 0, sizeof(*out));
    for (uint8_t i = 0; i < p->n && out->n < GIII_SET_PROFILE_ITEMS; i++) {
        int idx = giii_settings_find(s, p->items[i].key);
        if (idx < 0) {
            continue;
        }
        const giii_set_desc_t *d = &s->desc[idx];
        giii_set_val_t from, to, at_profiles;
        uint8_t layer = 0;
        effective(s, idx, NULL, &from, NULL);
        effective(s, idx, p, &to, &layer);
        giii_plan_row_t *r = &out->rows[out->n++];
        (void)snprintf(r->key, sizeof(r->key), "%s", d->key);
        (void)snprintf(r->label, sizeof(r->label), "%s", label_of(d));
        giii_settings_format(d, &from, r->from, sizeof(r->from));
        giii_settings_format(d, &to, r->to, sizeof(r->to));
        r->migrated = p->migrated[i];
        if (layer > GIII_SL_PROFILE) {
            /* the owner's own value stays; show what the profile would have set */
            default_of(d, &at_profiles);
            apply_item(d, &p->items[i], &at_profiles);
            giii_settings_format(d, &at_profiles, r->to, sizeof(r->to));
            r->status = GIII_PLAN_OVERRIDDEN;
            out->skipped++;
        } else if (strcmp(r->from, r->to) == 0) {
            r->status = GIII_PLAN_SAME;
        } else {
            r->status = GIII_PLAN_CHANGE;
            r->preview = needs_preview(d, &to);
            out->needs_trial = out->needs_trial || r->preview;
            out->restart = out->restart || (d->flags & GIII_SETF_RESTART);
            out->changes++;
        }
    }
    for (uint8_t i = 0; i < p->nskipped && out->n < GIII_SET_PROFILE_ITEMS; i++) {
        giii_plan_row_t *r = &out->rows[out->n++];
        int idx = giii_settings_find(s, p->skipped[i].key);
        (void)snprintf(r->key, sizeof(r->key), "%s", p->skipped[i].key);
        (void)snprintf(r->label, sizeof(r->label), "%.47s",
                       idx >= 0 ? label_of(&s->desc[idx]) : p->skipped[i].key);
        (void)snprintf(r->to, sizeof(r->to), "%.47s", p->skipped[i].detail);
        r->status = p->skipped[i].status;
        out->skipped++;
    }
}

/* --- transactions ------------------------------------------------------------------------------
 */

static void snapshot(giii_settings_t *s)
{
    s->before = s->st;
    s->have_before = true;
}

/* The parsed profiles follow st.active (after undo / load). */
static void reload_profiles(giii_settings_t *s)
{
    giii_set_profile_t *keep = malloc(sizeof(s->prof));
    if (keep == NULL) {
        return;
    }
    memcpy(keep, s->prof, sizeof(s->prof));
    uint8_t out = 0;
    for (uint8_t i = 0; i < s->st.nactive; i++) {
        const char *id = s->st.active[i];
        bool found = false;
        for (uint8_t k = 0; k < GIII_SET_MAX_PROFILES && !found; k++) {
            if (strcmp(keep[k].id, id) == 0) {
                s->prof[out] = keep[k];
                found = true;
            }
        }
        char *json = NULL;
        size_t len = 0;
        char why[96];
        if (!found && s->loader != NULL && s->loader(s->loader_ctx, id, &json, &len) == GIII_OK) {
            found = giii_settings_parse_profile(s, id, json, len, &s->prof[out], why,
                                                sizeof(why)) == GIII_OK;
        }
        free(json);
        if (found) {
            if (out != i) {
                memmove(s->st.active[out], s->st.active[i], sizeof(s->st.active[out]));
            }
            out++;
        } else {
            (void)snprintf(s->dropped, sizeof(s->dropped), "%s", id); /* removed or broken */
        }
    }
    s->st.nactive = out;
    for (uint8_t k = out; k < GIII_SET_MAX_PROFILES; k++) {
        memset(&s->prof[k], 0, sizeof(s->prof[k]));
    }
    free(keep);
}

giii_err_t giii_settings_enable(giii_settings_t *s, const giii_set_profile_t *p, int64_t now_us,
                                bool *trial)
{
    giii_plan_t *plan = malloc(sizeof(*plan));
    if (plan == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_settings_plan(s, p, plan);
    bool need = plan->needs_trial;
    free(plan);
    int at = -1;
    for (uint8_t i = 0; i < s->st.nactive; i++) {
        at = strcmp(s->st.active[i], p->id) == 0 ? i : at;
    }
    if (at < 0 && s->st.nactive >= GIII_SET_MAX_PROFILES) {
        return GIII_ERR_NO_SPACE;
    }
    if (s->trial) {
        (void)giii_settings_undo(s); /* one change on trial at a time */
    }
    snapshot(s);
    if (at < 0) {
        at = s->st.nactive++;
        (void)snprintf(s->st.active[at], sizeof(s->st.active[at]), "%s", p->id);
    }
    s->prof[at] = *p;
    s->trial = need;
    s->trial_until = now_us + GIII_SET_TRY_US;
    s->generation++;
    if (trial != NULL) {
        *trial = need;
    }
    return giii_settings_save(s); /* atomic: the old state or the new one survives a cut */
}

giii_err_t giii_settings_disable(giii_settings_t *s, const char *id)
{
    for (uint8_t i = 0; i < s->st.nactive; i++) {
        if (strcmp(s->st.active[i], id) == 0) {
            snapshot(s);
            s->trial = false;
            memmove(&s->st.active[i], &s->st.active[i + 1],
                    sizeof(s->st.active[0]) * (size_t)(s->st.nactive - i - 1));
            memmove(&s->prof[i], &s->prof[i + 1],
                    sizeof(s->prof[0]) * (size_t)(s->st.nactive - i - 1));
            s->st.nactive--;
            memset(&s->prof[s->st.nactive], 0, sizeof(s->prof[0]));
            s->generation++;
            return giii_settings_save(s);
        }
    }
    return GIII_ERR_NOT_FOUND;
}

giii_err_t giii_settings_confirm(giii_settings_t *s)
{
    if (!s->trial) {
        return GIII_ERR_STATE;
    }
    s->trial = false;
    return giii_settings_save(s);
}

giii_err_t giii_settings_undo(giii_settings_t *s)
{
    if (!s->have_before) {
        return GIII_ERR_STATE;
    }
    /* The swap goes through the heap: the state is ~12 KB (see giii_settings_save). */
    giii_set_state_t *now = malloc(sizeof(*now));
    if (now == NULL) {
        return GIII_ERR_NO_MEM;
    }
    *now = s->st;
    s->st = s->before;
    s->before = *now; /* undo of the undo */
    free(now);
    s->trial = false;
    reload_profiles(s);
    s->generation++;
    return giii_settings_save(s);
}

bool giii_settings_tick(giii_settings_t *s, int64_t now_us)
{
    if (s->trial && now_us >= s->trial_until) {
        (void)giii_settings_undo(s);
        return true;
    }
    return false;
}

/* --- persistence -------------------------------------------------------------------------------
 */

giii_err_t giii_settings_save(giii_settings_t *s)
{
    if (s->store == NULL) {
        return GIII_OK;
    }
    persisted_t *p = malloc(sizeof(*p));
    if (p == NULL) {
        return GIII_ERR_NO_MEM;
    }
    /* Field by field: a compound literal of this ~24 KB struct is built on the stack first
     * and overflowed the 8 KB main task on device. */
    memset(p, 0, sizeof(*p));
    p->magic = STATE_MAGIC;
    p->st = s->st;
    p->before = s->before;
    p->have_before = s->have_before;
    p->trial = s->trial;
    giii_err_t e = giii_save_write(s->store, STATE_SLOT, STATE_SCHEMA, p, sizeof(*p));
    free(p);
    return e;
}

giii_err_t giii_settings_load(giii_settings_t *s, giii_set_profile_loader_t loader, void *ctx,
                              bool *reverted)
{
    s->loader = loader;
    s->loader_ctx = ctx;
    s->dropped[0] = '\0';
    if (reverted != NULL) {
        *reverted = false;
    }
    if (s->store == NULL) {
        return GIII_OK;
    }
    persisted_t *p = malloc(sizeof(*p));
    if (p == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_save_info_t info;
    giii_err_t e =
        giii_save_read_compatible(s->store, STATE_SLOT, STATE_SCHEMA, p, sizeof(*p), &info);
    if (e == GIII_OK && (info.length != sizeof(*p) || p->magic != STATE_MAGIC)) {
        e = GIII_ERR_INCOMPATIBLE;
    }
    if (e == GIII_OK) {
        s->st = p->st;
        s->before = p->before;
        s->have_before = p->have_before;
        if (p->trial && p->have_before) {
            /* the power went (or the OS restarted) while a change was on trial */
            s->st = p->before;
            s->have_before = false;
            if (reverted != NULL) {
                *reverted = true;
            }
        }
        s->trial = false;
    } else {
        memset(&s->st, 0, sizeof(s->st));
        s->have_before = false;
    }
    free(p);
    reload_profiles(s);
    s->generation++;
    if (e == GIII_OK && reverted != NULL && *reverted) {
        (void)giii_settings_save(s);
    }
    return e == GIII_ERR_NOT_FOUND ? GIII_OK : e;
}

/* --- export ------------------------------------------------------------------------------------
 */

size_t giii_settings_export(const giii_settings_t *s, char *out, size_t cap)
{
    size_t at = 0;
#define EMIT(...)                                                                                  \
    do {                                                                                           \
        int w_ = snprintf(out + at, cap > at ? cap - at : 0, __VA_ARGS__);                         \
        at += w_ > 0 ? (size_t)w_ : 0;                                                             \
    } while (0)
    EMIT("{\n  \"schema\": %d,\n  \"$comment\": \"exported settings (#24): portable ones only\",\n"
         "  \"settings\": {",
         GIII_SET_SCHEMA);
    bool first = true;
    for (uint16_t i = 0; i < s->ndesc; i++) {
        const giii_set_desc_t *d = &s->desc[i];
        /* allow-list: only what is marked portable, never a secret or this unit's own value */
        if (!(d->flags & GIII_SETF_EXPORTABLE) ||
            (d->flags & (GIII_SETF_SECRET | GIII_SETF_DEVICE_LOCAL))) {
            continue;
        }
        giii_set_val_t v;
        uint8_t layer = 0;
        effective(s, i, NULL, &v, &layer);
        if (layer == GIII_SL_DEFAULT) {
            continue;
        }
        char text[GIII_SET_VAL_MAX];
        giii_settings_format(d, &v, text, sizeof(text));
        EMIT("%s\n    \"%s\": ", first ? "" : ",", d->key);
        first = false;
        if (d->type == GIII_SET_BOOL || d->type == GIII_SET_INT) {
            EMIT("%s", text);
        } else if (d->type == GIII_SET_LIST) {
            char items[GIII_SET_LIST_MAX][65];
            int n = list_split(v.s, items);
            EMIT("[");
            for (int k = 0; k < n; k++) {
                EMIT("%s\"%s\"", k ? ", " : "", items[k]);
            }
            EMIT("]");
        } else {
            /* ids and enum names: no characters that need escaping (checked when parsed) */
            EMIT("\"");
            for (const char *c = text; *c; c++) {
                if (*c == '"' || *c == '\\') {
                    EMIT("\\%c", *c);
                } else if ((unsigned char)*c >= 0x20) {
                    EMIT("%c", *c);
                }
            }
            EMIT("\"");
        }
    }
    EMIT("\n  }\n}\n");
#undef EMIT
    if (at >= cap) {
        return 0;
    }
    return at;
}
