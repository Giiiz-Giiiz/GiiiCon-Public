#include "giii/core/request.h"

#include <string.h>

giii_err_t giii_requests_init(giii_requests_t *r, giii_htable_t *handles, giii_request_rec_t *recs,
                              uint16_t capacity, giii_request_done_fn done, void *ctx)
{
    if (r == NULL || handles == NULL || recs == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(recs, 0, sizeof(*recs) * capacity);
    r->handles = handles;
    r->recs = recs;
    r->capacity = capacity;
    r->done = done;
    r->done_ctx = ctx;
    return GIII_OK;
}

giii_err_t giii_request_begin(giii_requests_t *r, giii_owner_t owner, int64_t deadline_us,
                              giii_request_cancel_fn cancel, void *cancel_ctx, giii_handle_t *out)
{
    for (uint16_t i = 0; i < r->capacity; i++) {
        giii_request_rec_t *rec = &r->recs[i];
        if (rec->used) {
            continue;
        }
        giii_err_t err = giii_htable_alloc(r->handles, GIII_HTYPE_REQUEST, owner, rec, out);
        if (err != GIII_OK) {
            return err;
        }
        rec->used = true;
        rec->owner = owner;
        rec->handle = *out;
        rec->deadline_us = deadline_us;
        rec->cancel = cancel;
        rec->cancel_ctx = cancel_ctx;
        return GIII_OK;
    }
    return GIII_ERR_QUOTA;
}

static void finish(giii_requests_t *r, giii_request_rec_t *rec, giii_err_t result, int32_t value,
                   bool tell_provider)
{
    giii_request_rec_t copy = *rec;
    giii_htable_free(r->handles, rec->handle, GIII_OWNER_OS);
    memset(rec, 0, sizeof(*rec));
    if (tell_provider && copy.cancel != NULL) {
        copy.cancel(copy.cancel_ctx, copy.handle, result);
    }
    if (r->done != NULL) {
        r->done(r->done_ctx, copy.owner, copy.handle, result, value);
    }
}

static giii_request_rec_t *rec_for(giii_requests_t *r, giii_handle_t h, giii_owner_t caller)
{
    void *obj = NULL;
    if (giii_htable_get(r->handles, h, GIII_HTYPE_REQUEST, caller, &obj) != GIII_OK) {
        return NULL;
    }
    return obj;
}

giii_err_t giii_request_complete(giii_requests_t *r, giii_handle_t req, giii_err_t result,
                                 int32_t value)
{
    giii_request_rec_t *rec = rec_for(r, req, GIII_OWNER_OS);
    if (rec == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    finish(r, rec, result, value, false);
    return GIII_OK;
}

giii_err_t giii_request_cancel(giii_requests_t *r, giii_handle_t req, giii_owner_t caller)
{
    giii_request_rec_t *rec = rec_for(r, req, caller);
    if (rec == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    finish(r, rec, GIII_ERR_CANCELLED, 0, true);
    return GIII_OK;
}

size_t giii_requests_expire(giii_requests_t *r, int64_t now_us)
{
    size_t n = 0;
    for (uint16_t i = 0; i < r->capacity; i++) {
        giii_request_rec_t *rec = &r->recs[i];
        if (rec->used && rec->deadline_us > 0 && now_us >= rec->deadline_us) {
            finish(r, rec, GIII_ERR_TIMEOUT, 0, true);
            n++;
        }
    }
    return n;
}

size_t giii_requests_cancel_owner(giii_requests_t *r, giii_owner_t owner)
{
    size_t n = 0;
    for (uint16_t i = 0; i < r->capacity; i++) {
        giii_request_rec_t *rec = &r->recs[i];
        if (rec->used && rec->owner == owner) {
            finish(r, rec, GIII_ERR_CANCELLED, 0, true);
            n++;
        }
    }
    return n;
}

size_t giii_requests_pending(const giii_requests_t *r, giii_owner_t owner)
{
    size_t n = 0;
    for (uint16_t i = 0; i < r->capacity; i++) {
        if (r->recs[i].used && r->recs[i].owner == owner) {
            n++;
        }
    }
    return n;
}
