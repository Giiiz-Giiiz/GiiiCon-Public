/*
 * Resource arbiter: leases on exclusive or shared resources (display, camera,
 * mic, audio.out, sd.volume, radio, external pins...).
 *
 * A request is granted, queued (GIII_LEASE_WAIT, granted later with an event),
 * or refused with GIII_ERR_BUSY plus who holds it — never silently stolen.
 * Only a higher priority with GIII_LEASE_PREEMPT can revoke a preemptible
 * holder, and the holder is told (#5 「奪い合いではなく結果または待機イベント」).
 */
#pragma once

#include "giii/core/handle.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint16_t giii_resource_id_t;

typedef enum {
    GIII_PRIO_BACKGROUND = 10,
    GIII_PRIO_APP = 20,
    GIII_PRIO_FOREGROUND = 30,
    GIII_PRIO_SYSTEM = 50, /* OS UI, recovery; only the supervisor grants this */
} giii_lease_prio_t;

enum {
    GIII_LEASE_WAIT = 1u << 0,        /* queue instead of failing when busy */
    GIII_LEASE_PREEMPT = 1u << 1,     /* may revoke lower-priority preemptible holders */
    GIII_LEASE_PREEMPTIBLE = 1u << 2, /* this lease may be revoked by higher priority */
};

typedef enum {
    GIII_LEASE_GRANTED = 1,
    GIII_LEASE_QUEUED = 2,
} giii_lease_state_t;

typedef enum {
    GIII_LEASE_NOTIFY_GRANTED = 1,
    GIII_LEASE_NOTIFY_REVOKED = 2,
} giii_lease_notify_t;

typedef void (*giii_lease_notify_fn)(void *ctx, giii_owner_t owner, giii_handle_t lease,
                                     giii_resource_id_t res, giii_lease_notify_t what);

typedef struct {
    const char *name;
    uint8_t max_holders; /* 1 = exclusive */
} giii_resource_desc_t;

typedef struct {
    bool used;
    uint8_t state;
    uint8_t prio;
    uint8_t flags;
    giii_resource_id_t res;
    giii_owner_t owner;
    giii_handle_t handle;
    uint32_t seq; /* FIFO order among equal priorities */
} giii_lease_rec_t;

typedef struct {
    giii_resource_desc_t desc;
    uint8_t holders;
} giii_resource_rec_t;

typedef struct {
    giii_htable_t *handles;
    giii_resource_rec_t *res;
    uint16_t res_capacity;
    uint16_t res_count;
    giii_lease_rec_t *leases;
    uint16_t lease_capacity;
    uint32_t seq;
    giii_lease_notify_fn notify;
    void *notify_ctx;
} giii_arbiter_t;

typedef struct {
    giii_lease_state_t state;
    giii_owner_t busy_owner; /* on GIII_ERR_BUSY: one current holder */
} giii_lease_result_t;

giii_err_t giii_arbiter_init(giii_arbiter_t *a, giii_htable_t *handles, giii_resource_rec_t *res,
                             uint16_t res_capacity, giii_lease_rec_t *leases,
                             uint16_t lease_capacity, giii_lease_notify_fn notify, void *ctx);
giii_err_t giii_arbiter_register(giii_arbiter_t *a, const giii_resource_desc_t *desc,
                                 giii_resource_id_t *out);
giii_err_t giii_arbiter_find(const giii_arbiter_t *a, const char *name, giii_resource_id_t *out);
giii_err_t giii_arbiter_acquire(giii_arbiter_t *a, giii_resource_id_t res, giii_owner_t owner,
                                uint8_t prio, uint8_t flags, giii_handle_t *lease,
                                giii_lease_result_t *result);
giii_err_t giii_arbiter_release(giii_arbiter_t *a, giii_handle_t lease, giii_owner_t caller);
size_t giii_arbiter_release_owner(giii_arbiter_t *a, giii_owner_t owner);
/* True when `lease` is a granted lease on `res` held by `caller`. */
bool giii_arbiter_holds(const giii_arbiter_t *a, giii_handle_t lease, giii_owner_t caller,
                        giii_resource_id_t res);
uint8_t giii_arbiter_holders(const giii_arbiter_t *a, giii_resource_id_t res, giii_owner_t *owners,
                             uint8_t max);
size_t giii_arbiter_count_owner(const giii_arbiter_t *a, giii_owner_t owner);

#ifdef __cplusplus
}
#endif
