#include "giii/core/arbiter.h"

#include <string.h>

giii_err_t giii_arbiter_init(giii_arbiter_t *a, giii_htable_t *handles, giii_resource_rec_t *res,
                             uint16_t res_capacity, giii_lease_rec_t *leases,
                             uint16_t lease_capacity, giii_lease_notify_fn notify, void *ctx)
{
    if (a == NULL || handles == NULL || res == NULL || leases == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(a, 0, sizeof(*a));
    memset(res, 0, sizeof(*res) * res_capacity);
    memset(leases, 0, sizeof(*leases) * lease_capacity);
    a->handles = handles;
    a->res = res;
    a->res_capacity = res_capacity;
    a->leases = leases;
    a->lease_capacity = lease_capacity;
    a->notify = notify;
    a->notify_ctx = ctx;
    return GIII_OK;
}

giii_err_t giii_arbiter_register(giii_arbiter_t *a, const giii_resource_desc_t *desc,
                                 giii_resource_id_t *out)
{
    if (desc == NULL || desc->name == NULL || desc->max_holders == 0) {
        return GIII_ERR_INVALID_ARG;
    }
    if (giii_arbiter_find(a, desc->name, out) == GIII_OK) {
        return GIII_ERR_EXISTS;
    }
    if (a->res_count >= a->res_capacity) {
        return GIII_ERR_NO_MEM;
    }
    a->res[a->res_count].desc = *desc;
    a->res[a->res_count].holders = 0;
    *out = a->res_count++;
    return GIII_OK;
}

giii_err_t giii_arbiter_find(const giii_arbiter_t *a, const char *name, giii_resource_id_t *out)
{
    for (uint16_t i = 0; i < a->res_count; i++) {
        if (strcmp(a->res[i].desc.name, name) == 0) {
            *out = i;
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

static void notify(giii_arbiter_t *a, giii_lease_rec_t *l, giii_lease_notify_t what)
{
    if (a->notify != NULL) {
        a->notify(a->notify_ctx, l->owner, l->handle, l->res, what);
    }
}

static giii_lease_rec_t *rec_for(const giii_arbiter_t *a, giii_handle_t h, giii_owner_t caller)
{
    void *obj = NULL;
    if (giii_htable_get(a->handles, h, GIII_HTYPE_LEASE, caller, &obj) != GIII_OK) {
        return NULL;
    }
    return obj;
}

static void drop(giii_arbiter_t *a, giii_lease_rec_t *l)
{
    if (l->state == GIII_LEASE_GRANTED) {
        a->res[l->res].holders--;
    }
    giii_htable_free(a->handles, l->handle, GIII_OWNER_OS);
    memset(l, 0, sizeof(*l));
}

/* Grants queued requests while capacity allows: highest priority, then FIFO. */
static void promote(giii_arbiter_t *a, giii_resource_id_t res)
{
    giii_resource_rec_t *r = &a->res[res];
    while (r->holders < r->desc.max_holders) {
        giii_lease_rec_t *best = NULL;
        for (uint16_t i = 0; i < a->lease_capacity; i++) {
            giii_lease_rec_t *l = &a->leases[i];
            if (!l->used || l->res != res || l->state != GIII_LEASE_QUEUED) {
                continue;
            }
            if (best == NULL || l->prio > best->prio ||
                (l->prio == best->prio && l->seq < best->seq)) {
                best = l;
            }
        }
        if (best == NULL) {
            return;
        }
        best->state = GIII_LEASE_GRANTED;
        r->holders++;
        notify(a, best, GIII_LEASE_NOTIFY_GRANTED);
    }
}

static giii_lease_rec_t *weakest_preemptible(giii_arbiter_t *a, giii_resource_id_t res,
                                             uint8_t prio)
{
    giii_lease_rec_t *victim = NULL;
    for (uint16_t i = 0; i < a->lease_capacity; i++) {
        giii_lease_rec_t *l = &a->leases[i];
        if (!l->used || l->res != res || l->state != GIII_LEASE_GRANTED) {
            continue;
        }
        if (!(l->flags & GIII_LEASE_PREEMPTIBLE) || l->prio >= prio) {
            continue;
        }
        if (victim == NULL || l->prio < victim->prio) {
            victim = l;
        }
    }
    return victim;
}

giii_err_t giii_arbiter_acquire(giii_arbiter_t *a, giii_resource_id_t res, giii_owner_t owner,
                                uint8_t prio, uint8_t flags, giii_handle_t *lease,
                                giii_lease_result_t *result)
{
    if (res >= a->res_count || lease == NULL || result == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(result, 0, sizeof(*result));
    result->busy_owner = GIII_OWNER_NONE;
    giii_resource_rec_t *r = &a->res[res];

    for (uint16_t i = 0; i < a->lease_capacity; i++) {
        giii_lease_rec_t *l = &a->leases[i];
        if (l->used && l->res == res && l->owner == owner) {
            *lease = l->handle; /* idempotent: one lease per owner and resource */
            result->state = (giii_lease_state_t)l->state;
            return GIII_ERR_EXISTS;
        }
    }

    bool available = r->holders < r->desc.max_holders;
    giii_lease_rec_t *victim = NULL;
    if (!available && (flags & GIII_LEASE_PREEMPT)) {
        victim = weakest_preemptible(a, res, prio);
    }
    if (!available && victim == NULL && !(flags & GIII_LEASE_WAIT)) {
        for (uint16_t i = 0; i < a->lease_capacity; i++) {
            giii_lease_rec_t *l = &a->leases[i];
            if (l->used && l->res == res && l->state == GIII_LEASE_GRANTED) {
                result->busy_owner = l->owner;
                break;
            }
        }
        return GIII_ERR_BUSY;
    }

    giii_lease_rec_t *slot = NULL;
    for (uint16_t i = 0; i < a->lease_capacity; i++) {
        if (!a->leases[i].used) {
            slot = &a->leases[i];
            break;
        }
    }
    if (slot == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_handle_t h;
    giii_err_t err = giii_htable_alloc(a->handles, GIII_HTYPE_LEASE, owner, slot, &h);
    if (err != GIII_OK) {
        return err;
    }
    if (victim != NULL) {
        giii_lease_rec_t revoked = *victim;
        drop(a, victim);
        notify(a, &revoked, GIII_LEASE_NOTIFY_REVOKED);
        available = true;
    }
    slot->used = true;
    slot->res = res;
    slot->owner = owner;
    slot->prio = prio;
    slot->flags = flags;
    slot->handle = h;
    slot->seq = a->seq++;
    if (available) {
        slot->state = GIII_LEASE_GRANTED;
        r->holders++;
    } else {
        slot->state = GIII_LEASE_QUEUED;
    }
    *lease = h;
    result->state = (giii_lease_state_t)slot->state;
    return GIII_OK;
}

giii_err_t giii_arbiter_release(giii_arbiter_t *a, giii_handle_t lease, giii_owner_t caller)
{
    giii_lease_rec_t *l = rec_for(a, lease, caller);
    if (l == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    giii_resource_id_t res = l->res;
    drop(a, l);
    promote(a, res);
    return GIII_OK;
}

size_t giii_arbiter_release_owner(giii_arbiter_t *a, giii_owner_t owner)
{
    size_t n = 0;
    for (uint16_t i = 0; i < a->lease_capacity; i++) {
        giii_lease_rec_t *l = &a->leases[i];
        if (l->used && l->owner == owner) {
            giii_resource_id_t res = l->res;
            drop(a, l);
            promote(a, res);
            n++;
        }
    }
    return n;
}

bool giii_arbiter_holds(const giii_arbiter_t *a, giii_handle_t lease, giii_owner_t caller,
                        giii_resource_id_t res)
{
    const giii_lease_rec_t *l = rec_for(a, lease, caller);
    return l != NULL && l->res == res && l->state == GIII_LEASE_GRANTED;
}

uint8_t giii_arbiter_holders(const giii_arbiter_t *a, giii_resource_id_t res, giii_owner_t *owners,
                             uint8_t max)
{
    uint8_t n = 0;
    for (uint16_t i = 0; i < a->lease_capacity && n < max; i++) {
        const giii_lease_rec_t *l = &a->leases[i];
        if (l->used && l->res == res && l->state == GIII_LEASE_GRANTED) {
            owners[n++] = l->owner;
        }
    }
    return n;
}

size_t giii_arbiter_count_owner(const giii_arbiter_t *a, giii_owner_t owner)
{
    size_t n = 0;
    for (uint16_t i = 0; i < a->lease_capacity; i++) {
        if (a->leases[i].used && a->leases[i].owner == owner) {
            n++;
        }
    }
    return n;
}
