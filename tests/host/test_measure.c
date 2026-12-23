#include "giii/buildinfo.h"
#include "giii/measure.h"
#include "giii/platform_fake.h"
#include "giii_test.h"

static giii_platform_fake_t fake;
static giii_platform_t platform;

static void setup(void)
{
    giii_platform_fake_init(&fake, &platform);
    fake.now_us = 1000;
    fake.auto_advance_us = 10;
}

static void test_meta_carries_build_identity(void)
{
    setup();
    giii_measure_t m;
    giii_measure_begin(&m, &platform, "boot");
    giii_measure_meta(&m);
    CHECK(fake.line_count == 1);
    const char *line = fake.lines[0];
    CHECK(strncmp(line, GIII_MEASURE_PREFIX, strlen(GIII_MEASURE_PREFIX)) == 0);
    CHECK_CONTAINS(line, "\"kind\":\"meta\"");
    CHECK_CONTAINS(line, "\"profile\":\"host\"");
    CHECK_CONTAINS(line, giii_build_info()->git_sha);
    CHECK_CONTAINS(line, "\"seq\":0,\"t_us\":1000");
}

static void test_memory_and_tasks(void)
{
    setup();
    fake.heap.internal.free_bytes = 4096;
    fake.heap.psram.total_bytes = 8u * 1024u * 1024u;
    fake.task_count = 2;
    snprintf(fake.tasks[0].name, GIII_TASK_NAME_MAX, "main");
    fake.tasks[0].stack_high_water_bytes = 1234;
    snprintf(fake.tasks[1].name, GIII_TASK_NAME_MAX, "idle");
    giii_measure_t m;
    giii_measure_begin(&m, &platform, "boot");
    CHECK(giii_measure_memory(&m, "boot") == 0);
    CHECK(giii_measure_tasks(&m) == 2);
    CHECK_CONTAINS(fake.lines[0], "\"internal_free\":4096");
    CHECK_CONTAINS(fake.lines[0], "\"psram_total\":8388608");
    CHECK_CONTAINS(fake.lines[1], "\"name\":\"main\",\"stack_hwm\":1234");
}

static void test_memory_failure_becomes_failed_result(void)
{
    setup();
    fake.heap_result = -5;
    giii_measure_t m;
    giii_measure_begin(&m, &platform, "boot");
    CHECK(giii_measure_memory(&m, "boot") == -5);
    CHECK(giii_measure_end(&m) == 1);
    CHECK_CONTAINS(fake.lines[0], "\"pass\":false");
    CHECK_CONTAINS(fake.lines[1], "\"kind\":\"end\"");
    CHECK_CONTAINS(fake.lines[1], "\"failed\":1");
}

static void test_strings_are_json_escaped(void)
{
    setup();
    giii_measure_t m;
    giii_measure_begin(&m, &platform, "esc");
    giii_measure_result(&m, "quote\"back\\slash", true, "line\nbreak");
    CHECK_CONTAINS(fake.lines[0], "quote\\\"back\\\\slash");
    CHECK_CONTAINS(fake.lines[0], "line\\u000abreak");
}

static void test_values_keep_precision(void)
{
    setup();
    giii_measure_t m;
    giii_measure_begin(&m, &platform, "num");
    giii_measure_value(&m, "flash", 16777216.0, "B");
    giii_measure_value(&m, "ratio", 0.25, "");
    CHECK_CONTAINS(fake.lines[0], "\"value\":16777216,");
    CHECK_CONTAINS(fake.lines[1], "\"value\":0.25,");
}

static void test_long_values_are_truncated_safely(void)
{
    setup();
    char big[1024];
    memset(big, 'a', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    giii_measure_t m;
    giii_measure_begin(&m, &platform, "long");
    giii_measure_result(&m, "big", true, big);
    CHECK(strlen(fake.lines[0]) < GIII_MEASURE_LINE_MAX);
}

static void test_json_string_respects_capacity(void)
{
    char buf[8];
    size_t len = giii_measure_json_string(buf, sizeof(buf), 0, "abcdefghijkl");
    CHECK(len < sizeof(buf));
    CHECK(buf[0] == '"');
    CHECK(buf[len - 1] == '"');
}

int main(void)
{
    RUN(test_meta_carries_build_identity);
    RUN(test_memory_and_tasks);
    RUN(test_memory_failure_becomes_failed_result);
    RUN(test_strings_are_json_escaped);
    RUN(test_values_keep_precision);
    RUN(test_long_values_are_truncated_safely);
    RUN(test_json_string_respects_capacity);
    TEST_EXIT();
}
