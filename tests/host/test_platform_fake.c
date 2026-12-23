#include "giii/platform_fake.h"
#include "giii_test.h"

static void test_clock_auto_advance(void)
{
    giii_platform_fake_t fake;
    giii_platform_t p;
    giii_platform_fake_init(&fake, &p);
    fake.now_us = 100;
    fake.auto_advance_us = 5;
    CHECK(p.monotonic_us(p.ctx) == 100);
    CHECK(p.monotonic_us(p.ctx) == 105);
}

static void test_heap_error_is_propagated(void)
{
    giii_platform_fake_t fake;
    giii_platform_t p;
    giii_platform_fake_init(&fake, &p);
    giii_heap_stats_t stats;
    fake.heap_result = -1;
    CHECK(p.heap_stats(p.ctx, &stats) == -1);
}

static void test_task_stats_respect_max(void)
{
    giii_platform_fake_t fake;
    giii_platform_t p;
    giii_platform_fake_init(&fake, &p);
    fake.task_count = 3;
    giii_task_stats_t out[2];
    CHECK(p.task_stats(p.ctx, out, 2) == 2);
}

static void test_line_capture_overflow_is_counted(void)
{
    giii_platform_fake_t fake;
    giii_platform_t p;
    giii_platform_fake_init(&fake, &p);
    for (int i = 0; i < GIII_FAKE_MAX_LINES + 3; i++) {
        p.write_line(p.ctx, "x");
    }
    CHECK(fake.line_count == GIII_FAKE_MAX_LINES);
    CHECK(fake.dropped_lines == 3);
}

int main(void)
{
    RUN(test_clock_auto_advance);
    RUN(test_heap_error_is_propagated);
    RUN(test_task_stats_respect_max);
    RUN(test_line_capture_overflow_is_counted);
    TEST_EXIT();
}
