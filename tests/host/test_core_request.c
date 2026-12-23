#include "giii/core/request.h"
#include "giii_test.h"

static giii_handle_slot_t slots[8];
static giii_htable_t ht;
static giii_request_rec_t recs[2];
static giii_requests_t rq;
static int done_count, cancel_count;
static giii_err_t last_result;

static void done(void *ctx, giii_owner_t owner, giii_handle_t req, giii_err_t result, int32_t v)
{
    (void)ctx;
    (void)owner;
    (void)req;
    (void)v;
    done_count++;
    last_result = result;
}

static void cancel(void *ctx, giii_handle_t req, giii_err_t why)
{
    (void)ctx;
    (void)req;
    (void)why;
    cancel_count++;
}

static void setup(void)
{
    giii_htable_init(&ht, slots, 8);
    giii_requests_init(&rq, &ht, recs, 2, done, NULL);
    done_count = cancel_count = 0;
}

static void test_complete_then_late_completion_is_stale(void)
{
    setup();
    giii_handle_t h;
    CHECK(giii_request_begin(&rq, 1, 1000, cancel, NULL, &h) == GIII_OK);
    CHECK(giii_request_complete(&rq, h, GIII_OK, 5) == GIII_OK);
    CHECK(done_count == 1 && last_result == GIII_OK && cancel_count == 0);
    CHECK(giii_request_complete(&rq, h, GIII_OK, 5) == GIII_ERR_STALE_HANDLE);
}

static void test_timeout_and_cancel(void)
{
    setup();
    giii_handle_t a, b, c;
    giii_request_begin(&rq, 1, 100, cancel, NULL, &a);
    giii_request_begin(&rq, 2, 0, cancel, NULL, &b); /* no deadline */
    CHECK(giii_request_begin(&rq, 1, 100, cancel, NULL, &c) == GIII_ERR_QUOTA);
    CHECK(giii_requests_expire(&rq, 99) == 0);
    CHECK(giii_requests_expire(&rq, 100) == 1);
    CHECK(last_result == GIII_ERR_TIMEOUT && cancel_count == 1);
    CHECK(giii_request_cancel(&rq, b, 1) == GIII_ERR_STALE_HANDLE); /* not owner */
    CHECK(giii_request_cancel(&rq, b, 2) == GIII_OK && last_result == GIII_ERR_CANCELLED);
    CHECK(ht.used == 0);
}

static void test_owner_exit_cancels(void)
{
    setup();
    giii_handle_t a, b;
    giii_request_begin(&rq, 3, 0, cancel, NULL, &a);
    giii_request_begin(&rq, 3, 0, NULL, NULL, &b);
    CHECK(giii_requests_pending(&rq, 3) == 2);
    CHECK(giii_requests_cancel_owner(&rq, 3) == 2);
    CHECK(cancel_count == 1 && done_count == 2 && giii_requests_pending(&rq, 3) == 0);
}

int main(void)
{
    RUN(test_complete_then_late_completion_is_stale);
    RUN(test_timeout_and_cancel);
    RUN(test_owner_exit_cancels);
    TEST_EXIT();
}
