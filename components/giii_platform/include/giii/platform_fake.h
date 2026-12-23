/*
 * Fake platform backend for host builds and unit tests. Every value the
 * services read is settable, and every emitted line is captured.
 */
#pragma once

#include "giii/platform.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_FAKE_MAX_TASKS 8
#define GIII_FAKE_MAX_LINES 64
#define GIII_FAKE_LINE_MAX 512

typedef struct {
    int64_t now_us;
    int64_t auto_advance_us; /* added to now_us after every monotonic_us() */
    int heap_result;
    giii_heap_stats_t heap;
    giii_task_stats_t tasks[GIII_FAKE_MAX_TASKS];
    size_t task_count;
    char lines[GIII_FAKE_MAX_LINES][GIII_FAKE_LINE_MAX];
    size_t line_count;
    size_t dropped_lines;
    int echo_stdout;
} giii_platform_fake_t;

void giii_platform_fake_init(giii_platform_fake_t *fake, giii_platform_t *out);

#ifdef __cplusplus
}
#endif
