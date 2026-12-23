/*
 * Hardware measurement harness.
 *
 * Emits one JSON object per line, prefixed with GIII_MEASURE_PREFIX, through the
 * platform's write_line. `giii measure parse` turns a raw serial log into
 * results.json / results.csv while keeping the raw log next to them.
 *
 * Line schema (v1), every record has v, suite, seq, t_us and kind:
 *   meta    build_id, git_sha, git_dirty, profile, board, idf, toolchain_lock
 *   memory  label, internal_{total,free,min_free,largest}, psram_{...}
 *   task    name, stack_hwm, prio
 *   value   name, value, unit
 *   result  name, pass, detail
 *   end     records, failed
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/platform.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_MEASURE_PREFIX "GIIIMEAS "
#define GIII_MEASURE_SCHEMA_VERSION 1
#define GIII_MEASURE_LINE_MAX 384

typedef struct {
    const giii_platform_t *platform;
    const char *suite;
    uint32_t seq;
    uint32_t failed;
} giii_measure_t;

void giii_measure_begin(giii_measure_t *m, const giii_platform_t *platform, const char *suite);
void giii_measure_meta(giii_measure_t *m);
int giii_measure_memory(giii_measure_t *m, const char *label);
size_t giii_measure_tasks(giii_measure_t *m);
void giii_measure_value(giii_measure_t *m, const char *name, double value, const char *unit);
void giii_measure_result(giii_measure_t *m, const char *name, bool pass, const char *detail);
/* Returns the number of failed results. */
uint32_t giii_measure_end(giii_measure_t *m);

#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#endif

#if defined(CONFIG_GIII_MEASURE_GPIO_MARKER)
/* Drives the marker GPIO (hardware-test profile only). */
void giii_measure_marker(bool level);
#else
static inline void giii_measure_marker(bool level)
{
    (void)level;
}
#endif

/* Appends `s` as a JSON string literal (with quotes) to buf; used by tests. */
size_t giii_measure_json_string(char *buf, size_t cap, size_t len, const char *s);

#ifdef __cplusplus
}
#endif
