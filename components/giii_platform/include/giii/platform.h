/*
 * GiiiCon platform abstraction (internal, not part of the public SDK ABI).
 *
 * OS services and the measurement harness talk to the hardware only through
 * this table, so the same logic runs against the ESP-IDF backend on the device
 * and against the fake backend on a PC (see platform_fake.h).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    size_t total_bytes;
    size_t free_bytes;
    size_t min_free_bytes;
    size_t largest_free_block;
} giii_heap_region_stats_t;

typedef struct {
    giii_heap_region_stats_t internal;
    giii_heap_region_stats_t psram; /* all zero when no PSRAM is mapped */
} giii_heap_stats_t;

#define GIII_TASK_NAME_MAX 16

typedef struct {
    char name[GIII_TASK_NAME_MAX];
    uint32_t stack_high_water_bytes; /* lowest remaining stack ever observed */
    uint32_t priority;
} giii_task_stats_t;

typedef struct giii_platform {
    void *ctx;
    int64_t (*monotonic_us)(void *ctx);
    int (*heap_stats)(void *ctx, giii_heap_stats_t *out);
    /* Returns the number of tasks written (<= max), or 0 when unsupported. */
    size_t (*task_stats)(void *ctx, giii_task_stats_t *out, size_t max);
    /* Writes one complete line of text (without trailing newline). */
    void (*write_line)(void *ctx, const char *line);
} giii_platform_t;

/* Backend selected at build time: ESP-IDF on target, fake on host. */
const giii_platform_t *giii_platform_default(void);

#ifdef __cplusplus
}
#endif
