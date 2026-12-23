/* The logical device registry (#26): one list for built-in, bus, USB and BLE devices. */
#include <stdio.h>
#include <string.h>

#include "giii/bus.h"

void giii_devreg_init(giii_devreg_t *r)
{
    memset(r, 0, sizeof(*r));
}

static bool feature_ok(const char *f)
{
    size_t n = f != NULL ? strlen(f) : 0;
    if (n == 0 || n >= GIII_DEVREG_FEATURE || strchr(f, '.') == NULL) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = f[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_')) {
            return false;
        }
    }
    return true;
}

int giii_devreg_add(giii_devreg_t *r, uint8_t source, const char *name, const char *feature,
                    const char *unit, uint32_t provider)
{
    if (!feature_ok(feature)) {
        return -1;
    }
    for (int i = 0; i < GIII_DEVREG_MAX; i++) {
        giii_devreg_entry_t *e = &r->e[i];
        if (e->used) {
            continue;
        }
        uint16_t gen = (uint16_t)(e->gen + 1);
        memset(e, 0, sizeof(*e));
        e->used = true;
        e->gen = gen;
        e->source = source;
        e->provider = provider;
        (void)snprintf(e->name, sizeof(e->name), "%s", name != NULL ? name : "");
        (void)snprintf(e->feature, sizeof(e->feature), "%s", feature);
        (void)snprintf(e->unit, sizeof(e->unit), "%s", unit != NULL ? unit : "");
        r->generation++;
        return i;
    }
    return -1;
}

void giii_devreg_remove(giii_devreg_t *r, int idx)
{
    if (idx >= 0 && idx < GIII_DEVREG_MAX && r->e[idx].used) {
        uint16_t gen = r->e[idx].gen;
        memset(&r->e[idx], 0, sizeof(r->e[idx]));
        r->e[idx].gen = gen;
        r->generation++;
    }
}

void giii_devreg_drop_provider(giii_devreg_t *r, uint32_t provider)
{
    for (int i = 0; i < GIII_DEVREG_MAX; i++) {
        if (r->e[i].used && r->e[i].provider == provider) {
            giii_devreg_remove(r, i);
        }
    }
}

static bool matches(const char *have, const char *want)
{
    size_t n = strlen(want);
    if (n >= 2 && want[n - 1] == '*' && want[n - 2] == '.') {
        return strncmp(have, want, n - 1) == 0; /* "input.*" */
    }
    return strcmp(have, want) == 0;
}

const giii_devreg_entry_t *giii_devreg_find(const giii_devreg_t *r, const char *feature)
{
    for (int i = 0; feature != NULL && i < GIII_DEVREG_MAX; i++) {
        if (r->e[i].used && matches(r->e[i].feature, feature)) {
            return &r->e[i];
        }
    }
    return NULL;
}

bool giii_devreg_has(const giii_devreg_t *r, const char *feature)
{
    return giii_devreg_find(r, feature) != NULL;
}

giii_err_t giii_devreg_publish(giii_devreg_t *r, uint32_t provider, const char *feature,
                               const float *v, uint8_t n, int64_t t_us)
{
    if (n > 3) {
        return GIII_ERR_INVALID_ARG;
    }
    for (int i = 0; feature != NULL && i < GIII_DEVREG_MAX; i++) {
        giii_devreg_entry_t *e = &r->e[i];
        if (e->used && strcmp(e->feature, feature) == 0) {
            if (e->provider != provider) {
                return GIII_ERR_DENIED; /* only the provider writes its values */
            }
            memcpy(e->value, v, sizeof(float) * n);
            e->nvalue = n;
            e->t_us = t_us;
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}
