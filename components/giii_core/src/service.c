#include "giii/core/service.h"

#include <stdio.h>
#include <string.h>

giii_err_t giii_registry_init(giii_registry_t *r, giii_service_desc_t *items, uint16_t capacity)
{
    if (r == NULL || items == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    r->items = items;
    r->capacity = capacity;
    r->count = 0;
    return GIII_OK;
}

static const giii_service_desc_t *find(const giii_registry_t *r, const char *name)
{
    for (uint16_t i = 0; i < r->count; i++) {
        if (strcmp(r->items[i].name, name) == 0) {
            return &r->items[i];
        }
    }
    return NULL;
}

giii_err_t giii_registry_add(giii_registry_t *r, const giii_service_desc_t *desc)
{
    if (desc == NULL || desc->name == NULL || desc->ops == NULL ||
        desc->ops->struct_size < sizeof(giii_service_header_t)) {
        return GIII_ERR_INVALID_ARG;
    }
    if (find(r, desc->name) != NULL) {
        return GIII_ERR_EXISTS;
    }
    if (r->count >= r->capacity) {
        return GIII_ERR_NO_MEM;
    }
    r->items[r->count++] = *desc;
    return GIII_OK;
}

static void explain(char *why, size_t len, const char *fmt, const char *name, unsigned a,
                    unsigned b)
{
    if (why != NULL && len > 0) {
        (void)snprintf(why, len, fmt, name, a, b);
    }
}

giii_err_t giii_registry_get(const giii_registry_t *r, const char *name, uint16_t major,
                             uint16_t min_minor, uint32_t min_struct_size,
                             const giii_service_header_t **ops, char *why, size_t why_len)
{
    const giii_service_desc_t *d = find(r, name);
    if (d == NULL) {
        explain(why, why_len, "service %s is not provided by this OS (%u.%u)", name, major,
                min_minor);
        return GIII_ERR_UNSUPPORTED;
    }
    const giii_service_header_t *h = d->ops;
    if (h->major != major) {
        explain(why, why_len, "service %s major %u, app needs %u", name, h->major, major);
        return GIII_ERR_INCOMPATIBLE;
    }
    if (h->minor < min_minor) {
        explain(why, why_len, "service %s minor %u, app needs >= %u", name, h->minor, min_minor);
        return GIII_ERR_INCOMPATIBLE;
    }
    if (h->struct_size < min_struct_size) {
        explain(why, why_len, "service %s table is %u bytes, app expects %u", name,
                (unsigned)h->struct_size, (unsigned)min_struct_size);
        return GIII_ERR_INCOMPATIBLE;
    }
    *ops = h;
    return GIII_OK;
}

void giii_registry_owner_exit(const giii_registry_t *r, giii_owner_t owner)
{
    for (uint16_t i = 0; i < r->count; i++) {
        if (r->items[i].on_owner_exit != NULL) {
            r->items[i].on_owner_exit(r->items[i].ctx, owner);
        }
    }
}

void giii_registry_permission_revoked(const giii_registry_t *r, giii_owner_t owner, uint32_t perms)
{
    for (uint16_t i = 0; i < r->count; i++) {
        if (r->items[i].on_permission_revoked != NULL) {
            r->items[i].on_permission_revoked(r->items[i].ctx, owner, perms);
        }
    }
}
