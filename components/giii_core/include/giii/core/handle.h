/*
 * Handle table: the only way objects cross the app/OS boundary.
 *
 * A handle encodes a slot index, a generation counter and a type. Lookups check
 * all three plus the owner, so stale, forged, wrong-type and other-app handles
 * are rejected instead of dereferenced (#5, #9 "偽handle").
 */
#pragma once

#include "giii/core/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *object;
    giii_owner_t owner;
    uint16_t generation; /* 10 significant bits; 0 = never used */
    uint8_t type;
    bool used;
} giii_handle_slot_t;

typedef struct {
    giii_handle_slot_t *slots;
    uint16_t capacity;
    uint16_t used;
    uint16_t high_water;
} giii_htable_t;

/* Called for each handle revoked by giii_htable_revoke_owner (object cleanup). */
typedef void (*giii_handle_revoke_fn)(void *ctx, giii_handle_t h, uint8_t type, void *object);

giii_err_t giii_htable_init(giii_htable_t *t, giii_handle_slot_t *slots, uint16_t capacity);
giii_err_t giii_htable_alloc(giii_htable_t *t, uint8_t type, giii_owner_t owner, void *object,
                             giii_handle_t *out);
/* type GIII_HTYPE_ANY skips the type check; owner GIII_OWNER_OS may look up anything. */
giii_err_t giii_htable_get(const giii_htable_t *t, giii_handle_t h, uint8_t type,
                           giii_owner_t caller, void **object);
giii_err_t giii_htable_free(giii_htable_t *t, giii_handle_t h, giii_owner_t caller);
size_t giii_htable_revoke_owner(giii_htable_t *t, giii_owner_t owner, giii_handle_revoke_fn fn,
                                void *ctx);
size_t giii_htable_count_owner(const giii_htable_t *t, giii_owner_t owner, uint8_t type);

static inline uint8_t giii_handle_type(giii_handle_t h)
{
    return (uint8_t)(h >> 26);
}

#ifdef __cplusplus
}
#endif
