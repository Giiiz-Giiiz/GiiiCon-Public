#include "giii/trust.h"

#include <stdio.h>
#include <string.h>

#define TRUST_SLOT "trust"
#define TRUST_SCHEMA 1

void giii_trust_init(giii_trust_t *t, giii_saves_t *store)
{
    memset(t, 0, sizeof(*t));
    t->store = store;
}

giii_err_t giii_identity_make(giii_identity_t *out, giii_origin_t origin, const char *key,
                              const char *id)
{
    memset(out, 0, sizeof(*out));
    if (key == NULL || id == NULL || strlen(key) == 0 || strlen(key) > GIII_TRUST_KEY_MAX ||
        strlen(id) == 0 || strlen(id) > GIII_TRUST_ID_MAX) {
        return GIII_ERR_INVALID_ARG;
    }
    out->origin = (uint8_t)origin;
    memcpy(out->key, key, strlen(key) + 1);
    memcpy(out->id, id, strlen(id) + 1);
    return GIII_OK;
}

bool giii_identity_equal(const giii_identity_t *a, const giii_identity_t *b)
{
    return strcmp(a->key, b->key) == 0 && strcmp(a->id, b->id) == 0;
}

giii_identity_match_t giii_identity_compare(const giii_identity_t *installed,
                                            const giii_identity_t *candidate)
{
    if (installed == NULL || installed->id[0] == '\0') {
        return GIII_TRUST_NEW_PACKAGE;
    }
    if (strcmp(installed->id, candidate->id) != 0) {
        return GIII_TRUST_NEW_PACKAGE;
    }
    /* Identity is the key, not the id: a local build never silently replaces a signed one. */
    return strcmp(installed->key, candidate->key) == 0 ? GIII_TRUST_SAME
                                                       : GIII_TRUST_PUBLISHER_CHANGED;
}

static const giii_trust_record_t *find(const giii_trust_state_t *s, const giii_identity_t *who)
{
    for (int i = 0; i < GIII_TRUST_MAX_RECORDS; i++) {
        if (s->records[i].used && giii_identity_equal(&s->records[i].who, who)) {
            return &s->records[i];
        }
    }
    return NULL;
}

static bool project_trusted(const giii_trust_state_t *s, const char *key)
{
    if (!s->developer_mode) {
        return false;
    }
    for (int i = 0; i < 8; i++) {
        if (s->trusted_projects[i][0] != '\0' && strcmp(s->trusted_projects[i], key) == 0) {
            return true;
        }
    }
    return false;
}

giii_trust_decision_t giii_trust_evaluate(const giii_trust_t *t, const giii_identity_t *who,
                                          uint32_t requested)
{
    giii_trust_decision_t d = {0};
    requested &= ~(uint32_t)GIII_PERM_SYSTEM; /* never grantable to packages */
    uint32_t free_caps = requested & ~(uint32_t)GIII_TRUST_CONSENT_GROUPS;
    uint32_t gated = requested & GIII_TRUST_CONSENT_GROUPS;
    d.granted = free_caps;

    if (who->origin == GIII_ORIGIN_BUILTIN) {
        d.granted |= gated & ~(uint32_t)GIII_PERM_NATIVE; /* firmware code is already trusted */
        return d;
    }
    if ((gated & (GIII_PERM_EXPERIMENTAL_API | GIII_PERM_NATIVE)) &&
        who->origin == GIII_ORIGIN_DEV_PROJECT && !t->state.developer_mode) {
        /* Developer projects need Developer Mode for experimental/native features. */
        d.denied |= gated & (GIII_PERM_EXPERIMENTAL_API | GIII_PERM_NATIVE);
        gated &= ~(uint32_t)(GIII_PERM_EXPERIMENTAL_API | GIII_PERM_NATIVE);
    }
    if (who->origin == GIII_ORIGIN_DEV_PROJECT && project_trusted(&t->state, who->key)) {
        d.granted |= gated; /* owner trusted this project wholesale: rebuilds never re-ask */
        d.native_warning = false;
        return d;
    }
    const giii_trust_record_t *r = find(&t->state, who);
    uint32_t remembered_allow = r ? r->granted : 0;
    uint32_t remembered_deny = r ? r->denied : 0;
    d.granted |= gated & remembered_allow;
    d.denied |= gated & remembered_deny;
    d.needs_consent = gated & ~remembered_allow & ~remembered_deny;
    d.native_warning = (d.needs_consent & GIII_PERM_NATIVE) != 0;
    return d;
}

static giii_trust_record_t *find_or_add(giii_trust_state_t *s, const giii_identity_t *who)
{
    giii_trust_record_t *r = (giii_trust_record_t *)find(s, who);
    if (r != NULL) {
        return r;
    }
    for (int i = 0; i < GIII_TRUST_MAX_RECORDS; i++) {
        if (!s->records[i].used) {
            memset(&s->records[i], 0, sizeof(s->records[i]));
            s->records[i].used = true;
            s->records[i].who = *who;
            return &s->records[i];
        }
    }
    return NULL;
}

giii_err_t giii_trust_answer(giii_trust_t *t, const giii_identity_t *who, uint32_t asked,
                             uint32_t allowed, bool remember)
{
    if ((allowed & ~asked) != 0 || (asked & GIII_PERM_SYSTEM)) {
        return GIII_ERR_INVALID_ARG; /* cannot grant what was not asked */
    }
    if (!remember) {
        return GIII_OK; /* caller grants for this run via giii_sup_grant only */
    }
    giii_trust_record_t *r = find_or_add(&t->state, who);
    if (r == NULL) {
        return GIII_ERR_NO_SPACE;
    }
    r->granted = (r->granted & ~asked) | allowed;
    r->denied = (r->denied & ~asked) | (asked & ~allowed);
    t->dirty = true;
    return GIII_OK;
}

giii_err_t giii_trust_forget(giii_trust_t *t, const giii_identity_t *who)
{
    giii_trust_record_t *r = (giii_trust_record_t *)find(&t->state, who);
    if (r == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    memset(r, 0, sizeof(*r));
    t->dirty = true;
    return GIII_OK;
}

giii_err_t giii_trust_set_developer_mode(giii_trust_t *t, bool on)
{
    t->state.developer_mode = on;
    t->dirty = true;
    return GIII_OK;
}

giii_err_t giii_trust_trust_project(giii_trust_t *t, const char *project_key)
{
    if (project_key == NULL || strncmp(project_key, "local:", 6) != 0 ||
        strlen(project_key) > GIII_TRUST_KEY_MAX) {
        return GIII_ERR_INVALID_ARG;
    }
    if (!t->state.developer_mode) {
        return GIII_ERR_STATE;
    }
    int free_slot = -1;
    for (int i = 0; i < 8; i++) {
        if (strcmp(t->state.trusted_projects[i], project_key) == 0) {
            return GIII_OK;
        }
        if (free_slot < 0 && t->state.trusted_projects[i][0] == '\0') {
            free_slot = i;
        }
    }
    if (free_slot < 0) {
        return GIII_ERR_NO_SPACE;
    }
    memcpy(t->state.trusted_projects[free_slot], project_key, strlen(project_key) + 1);
    t->dirty = true;
    return GIII_OK;
}

giii_err_t giii_trust_untrust_project(giii_trust_t *t, const char *project_key)
{
    for (int i = 0; i < 8; i++) {
        if (strcmp(t->state.trusted_projects[i], project_key) == 0) {
            t->state.trusted_projects[i][0] = '\0';
            t->dirty = true;
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

giii_err_t giii_trust_load(giii_trust_t *t)
{
    if (t->store == NULL) {
        return GIII_OK;
    }
    giii_save_info_t info;
    /* after an OS rollback: the newest generation this OS wrote, not a newer OS's (#28) */
    giii_err_t err = giii_save_read_compatible(t->store, TRUST_SLOT, TRUST_SCHEMA, &t->state,
                                               sizeof(t->state), &info);
    if (err == GIII_ERR_NOT_FOUND) {
        memset(&t->state, 0, sizeof(t->state));
        return GIII_OK;
    }
    if (err == GIII_OK && (info.schema != TRUST_SCHEMA || info.length != sizeof(t->state))) {
        err = GIII_ERR_INCOMPATIBLE;
    }
    if (err != GIII_OK) {
        /* Fail closed for consent, open for creativity: forget decisions, keep the device usable.
         */
        memset(&t->state, 0, sizeof(t->state));
    }
    t->dirty = false;
    return err;
}

giii_err_t giii_trust_save(giii_trust_t *t)
{
    if (t->store == NULL || !t->dirty) {
        return GIII_OK;
    }
    giii_err_t err =
        giii_save_write(t->store, TRUST_SLOT, TRUST_SCHEMA, &t->state, sizeof(t->state));
    if (err == GIII_OK) {
        t->dirty = false;
    }
    return err;
}

static struct {
    bool active;
    giii_owner_t owner;
} s_indicators[GIII_INDICATOR_COUNT];

void giii_privacy_set(giii_indicator_t which, giii_owner_t owner, bool active)
{
    if ((unsigned)which < GIII_INDICATOR_COUNT) {
        s_indicators[which].active = active;
        s_indicators[which].owner = active ? owner : GIII_OWNER_NONE;
    }
}

bool giii_privacy_active(giii_indicator_t which, giii_owner_t *owner)
{
    if ((unsigned)which >= GIII_INDICATOR_COUNT) {
        return false;
    }
    if (owner != NULL) {
        *owner = s_indicators[which].owner;
    }
    return s_indicators[which].active;
}

void giii_privacy_clear_owner(giii_owner_t owner)
{
    for (int i = 0; i < GIII_INDICATOR_COUNT; i++) {
        if (s_indicators[i].active && s_indicators[i].owner == owner) {
            s_indicators[i].active = false;
            s_indicators[i].owner = GIII_OWNER_NONE;
        }
    }
}

giii_err_t giii_trust_identity_of(const giii_app_desc_t *desc, giii_identity_t *out)
{
    const char *key = desc->publisher_key;
    if (key == NULL || key[0] == '\0') {
        key = desc->origin == GIII_ORIGIN_BUILTIN ? "builtin" : "local:unknown";
    }
    return giii_identity_make(out, (giii_origin_t)desc->origin, key, desc->id);
}

uint32_t giii_trust_permissions_for(void *ctx, const giii_app_desc_t *desc)
{
    giii_identity_t who;
    if (giii_trust_identity_of(desc, &who) != GIII_OK) {
        return 0;
    }
    return giii_trust_evaluate(ctx, &who, desc->permissions).granted;
}
