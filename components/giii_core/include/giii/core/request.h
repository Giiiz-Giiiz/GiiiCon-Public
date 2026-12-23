/*
 * Asynchronous requests: long operations return a request handle at once and
 * complete later with an event, so UI and audio never block on a service.
 * Every request has a deadline; the supervisor tick completes overdue ones
 * with GIII_ERR_TIMEOUT, and cancellation is always possible.
 */
#pragma once

#include "giii/core/handle.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*giii_request_cancel_fn)(void *ctx, giii_handle_t req, giii_err_t why);
/* Delivers the completion to the owner (normally posts GIII_EVT_REQUEST_DONE). */
typedef void (*giii_request_done_fn)(void *ctx, giii_owner_t owner, giii_handle_t req,
                                     giii_err_t result, int32_t value);

typedef struct {
    bool used;
    giii_owner_t owner;
    giii_handle_t handle;
    int64_t deadline_us;
    giii_request_cancel_fn cancel; /* provider side: stop the work */
    void *cancel_ctx;
} giii_request_rec_t;

typedef struct {
    giii_htable_t *handles;
    giii_request_rec_t *recs;
    uint16_t capacity;
    giii_request_done_fn done;
    void *done_ctx;
} giii_requests_t;

giii_err_t giii_requests_init(giii_requests_t *r, giii_htable_t *handles, giii_request_rec_t *recs,
                              uint16_t capacity, giii_request_done_fn done, void *ctx);
giii_err_t giii_request_begin(giii_requests_t *r, giii_owner_t owner, int64_t deadline_us,
                              giii_request_cancel_fn cancel, void *cancel_ctx, giii_handle_t *out);
/* Provider completes; GIII_ERR_STALE_HANDLE if it already timed out or was cancelled. */
giii_err_t giii_request_complete(giii_requests_t *r, giii_handle_t req, giii_err_t result,
                                 int32_t value);
giii_err_t giii_request_cancel(giii_requests_t *r, giii_handle_t req, giii_owner_t caller);
size_t giii_requests_expire(giii_requests_t *r, int64_t now_us);
size_t giii_requests_cancel_owner(giii_requests_t *r, giii_owner_t owner);
size_t giii_requests_pending(const giii_requests_t *r, giii_owner_t owner);

#ifdef __cplusplus
}
#endif
