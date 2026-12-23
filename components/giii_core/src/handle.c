#include "giii/core/handle.h"

#include <string.h>

#define GEN_BITS 10u
#define GEN_MASK ((1u << GEN_BITS) - 1u)

static giii_handle_t encode(uint8_t type, uint16_t gen, uint16_t index)
{
    return ((giii_handle_t)type << 26) | ((giii_handle_t)(gen & GEN_MASK) << 16) | index;
}

giii_err_t giii_htable_init(giii_htable_t *t, giii_handle_slot_t *slots, uint16_t capacity)
{
    if (t == NULL || slots == NULL || capacity == 0) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(slots, 0, sizeof(*slots) * capacity);
    t->slots = slots;
    t->capacity = capacity;
    t->used = 0;
    t->high_water = 0;
    return GIII_OK;
}

giii_err_t giii_htable_alloc(giii_htable_t *t, uint8_t type, giii_owner_t owner, void *object,
                             giii_handle_t *out)
{
    if (t == NULL || out == NULL || type == GIII_HTYPE_ANY || type > GIII_HTYPE_MAX) {
        return GIII_ERR_INVALID_ARG;
    }
    for (uint16_t i = 0; i < t->capacity; i++) {
        giii_handle_slot_t *s = &t->slots[i];
        if (s->used) {
            continue;
        }
        /* Generation 0 is reserved so that a zeroed handle never matches. */
        s->generation = (uint16_t)((s->generation + 1u) & GEN_MASK);
        if (s->generation == 0) {
            s->generation = 1;
        }
        s->used = true;
        s->type = type;
        s->owner = owner;
        s->object = object;
        t->used++;
        if (t->used > t->high_water) {
            t->high_water = t->used;
        }
        *out = encode(type, s->generation, i);
        return GIII_OK;
    }
    return GIII_ERR_NO_MEM;
}

static giii_err_t lookup(const giii_htable_t *t, giii_handle_t h, uint8_t type, giii_owner_t caller,
                         giii_handle_slot_t **slot)
{
    if (t == NULL || h == GIII_HANDLE_INVALID) {
        return GIII_ERR_STALE_HANDLE;
    }
    uint16_t index = (uint16_t)(h & 0xffffu);
    uint16_t gen = (uint16_t)((h >> 16) & GEN_MASK);
    uint8_t htype = giii_handle_type(h);
    if (index >= t->capacity) {
        return GIII_ERR_STALE_HANDLE;
    }
    giii_handle_slot_t *s = &t->slots[index];
    if (!s->used || s->generation != gen || s->type != htype) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (type != GIII_HTYPE_ANY && htype != type) {
        return GIII_ERR_INVALID_ARG;
    }
    /* Another app's handle looks exactly like a stale one: no information leak. */
    if (caller != GIII_OWNER_OS && s->owner != caller) {
        return GIII_ERR_STALE_HANDLE;
    }
    *slot = s;
    return GIII_OK;
}

giii_err_t giii_htable_get(const giii_htable_t *t, giii_handle_t h, uint8_t type,
                           giii_owner_t caller, void **object)
{
    giii_handle_slot_t *s = NULL;
    giii_err_t err = lookup(t, h, type, caller, &s);
    if (err == GIII_OK && object != NULL) {
        *object = s->object;
    }
    return err;
}

giii_err_t giii_htable_free(giii_htable_t *t, giii_handle_t h, giii_owner_t caller)
{
    giii_handle_slot_t *s = NULL;
    giii_err_t err = lookup(t, h, GIII_HTYPE_ANY, caller, &s);
    if (err != GIII_OK) {
        return err;
    }
    s->used = false;
    s->object = NULL;
    s->owner = GIII_OWNER_NONE;
    t->used--;
    return GIII_OK;
}

size_t giii_htable_revoke_owner(giii_htable_t *t, giii_owner_t owner, giii_handle_revoke_fn fn,
                                void *ctx)
{
    size_t n = 0;
    for (uint16_t i = 0; i < t->capacity; i++) {
        giii_handle_slot_t *s = &t->slots[i];
        if (!s->used || s->owner != owner) {
            continue;
        }
        giii_handle_t h = encode(s->type, s->generation, i);
        void *object = s->object;
        uint8_t type = s->type;
        s->used = false;
        s->object = NULL;
        s->owner = GIII_OWNER_NONE;
        t->used--;
        n++;
        if (fn != NULL) {
            fn(ctx, h, type, object);
        }
    }
    return n;
}

size_t giii_htable_count_owner(const giii_htable_t *t, giii_owner_t owner, uint8_t type)
{
    size_t n = 0;
    for (uint16_t i = 0; i < t->capacity; i++) {
        const giii_handle_slot_t *s = &t->slots[i];
        if (s->used && s->owner == owner && (type == GIII_HTYPE_ANY || s->type == type)) {
            n++;
        }
    }
    return n;
}
