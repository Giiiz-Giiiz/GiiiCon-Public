#include "giii/core/event.h"
#include "giii_test.h"

static giii_event_t buf[8];
static giii_equeue_t q;

static giii_event_t ev(uint16_t type, uint16_t key, int32_t a)
{
    giii_event_t e = {.type = type, .key = key, .a = a};
    return e;
}

static void test_fifo(void)
{
    giii_equeue_init(&q, buf, 8, 2);
    for (int i = 0; i < 3; i++) {
        giii_event_t e = ev(GIII_EVT_USER, 0, i);
        giii_equeue_push(&q, &e);
    }
    giii_event_t out;
    for (int i = 0; i < 3; i++) {
        CHECK(giii_equeue_pop(&q, &out) && out.a == i);
    }
    CHECK(!giii_equeue_pop(&q, &out));
}

static void test_flood_never_drops_system_events(void)
{
    giii_equeue_init(&q, buf, 8, 2);
    giii_event_t stop = ev(GIII_EVT_STOP, 0, 99);
    giii_equeue_push(&q, &stop);
    for (int i = 0; i < 1000; i++) {
        giii_event_t e = ev(GIII_EVT_USER, 0, i);
        CHECK(giii_equeue_push(&q, &e) == GIII_OK);
    }
    giii_event_t home = ev(GIII_EVT_FOREGROUND, 0, 7);
    CHECK(giii_equeue_push(&q, &home) == GIII_OK);
    CHECK(q.dropped > 0);
    int seen_stop = 0, seen_fg = 0, last_user = -1;
    giii_event_t out;
    while (giii_equeue_pop(&q, &out)) {
        seen_stop += out.type == GIII_EVT_STOP;
        seen_fg += out.type == GIII_EVT_FOREGROUND;
        if (out.type == GIII_EVT_USER) {
            last_user = out.a;
        }
    }
    CHECK(seen_stop == 1 && seen_fg == 1);
    CHECK(last_user == 999); /* newest ordinary events survive */
}

static void test_coalescing(void)
{
    giii_equeue_init(&q, buf, 8, 2);
    for (int i = 0; i < 50; i++) {
        giii_event_t e = ev(GIII_EVT_INPUT, 3, i);
        giii_equeue_push(&q, &e);
    }
    CHECK(q.count == 1 && q.coalesced == 49);
    giii_event_t out;
    CHECK(giii_equeue_pop(&q, &out) && out.a == 49);
}

static void test_system_overflow_reported(void)
{
    giii_equeue_init(&q, buf, 8, 2);
    giii_err_t last = GIII_OK;
    for (int i = 0; i < 9; i++) {
        giii_event_t e = ev(GIII_EVT_REQUEST_DONE, 0, i);
        last = giii_equeue_push(&q, &e);
    }
    CHECK(last == GIII_ERR_OVERFLOW);
}

int main(void)
{
    RUN(test_fifo);
    RUN(test_flood_never_drops_system_events);
    RUN(test_coalescing);
    RUN(test_system_overflow_reported);
    TEST_EXIT();
}
