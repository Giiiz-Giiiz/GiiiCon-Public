#include "giii/platform_fake.h"

#include <stdio.h>
#include <string.h>

static int64_t fake_monotonic_us(void *ctx)
{
    giii_platform_fake_t *fake = ctx;
    int64_t now = fake->now_us;
    fake->now_us += fake->auto_advance_us;
    return now;
}

static int fake_heap_stats(void *ctx, giii_heap_stats_t *out)
{
    giii_platform_fake_t *fake = ctx;
    if (fake->heap_result != 0) {
        return fake->heap_result;
    }
    *out = fake->heap;
    return 0;
}

static size_t fake_task_stats(void *ctx, giii_task_stats_t *out, size_t max)
{
    giii_platform_fake_t *fake = ctx;
    size_t n = fake->task_count < max ? fake->task_count : max;
    memcpy(out, fake->tasks, n * sizeof(*out));
    return n;
}

static void fake_write_line(void *ctx, const char *line)
{
    giii_platform_fake_t *fake = ctx;
    if (fake->echo_stdout) {
        puts(line);
    }
    if (fake->line_count >= GIII_FAKE_MAX_LINES) {
        fake->dropped_lines++;
        return;
    }
    (void)snprintf(fake->lines[fake->line_count], GIII_FAKE_LINE_MAX, "%s", line);
    fake->line_count++;
}

void giii_platform_fake_init(giii_platform_fake_t *fake, giii_platform_t *out)
{
    memset(fake, 0, sizeof(*fake));
    out->ctx = fake;
    out->monotonic_us = fake_monotonic_us;
    out->heap_stats = fake_heap_stats;
    out->task_stats = fake_task_stats;
    out->write_line = fake_write_line;
}

#ifndef ESP_PLATFORM
/* On the host the default platform is a fake that echoes to stdout. */
const giii_platform_t *giii_platform_default(void)
{
    static giii_platform_fake_t fake;
    static giii_platform_t platform;
    static int initialised;
    if (!initialised) {
        giii_platform_fake_init(&fake, &platform);
        fake.echo_stdout = 1;
        initialised = 1;
    }
    return &platform;
}
#endif
