#include "giii/measure.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/buildinfo.h"

#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#if defined(CONFIG_GIII_PROFILE_RELEASE) && defined(CONFIG_GIII_MEASURE_ENABLE)
#error "measurement output must not be compiled into release builds"
#endif
#endif

typedef struct {
    char buf[GIII_MEASURE_LINE_MAX];
    size_t len;
} line_t;

static void append(line_t *l, const char *fmt, ...)
{
    if (l->len >= sizeof(l->buf)) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(l->buf + l->len, sizeof(l->buf) - l->len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        l->len += (size_t)n;
        if (l->len >= sizeof(l->buf)) {
            l->len = sizeof(l->buf) - 1;
        }
    }
}

size_t giii_measure_json_string(char *buf, size_t cap, size_t len, const char *s)
{
    if (s == NULL) {
        s = "";
    }
    /* Reserve room for the closing quote and NUL. */
    if (len + 3 > cap) {
        return len;
    }
    buf[len++] = '"';
    for (; *s != '\0' && len + 8 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            buf[len++] = '\\';
            buf[len++] = (char)c;
        } else if (c < 0x20) {
            len += (size_t)snprintf(buf + len, cap - len, "\\u%04x", c);
        } else {
            buf[len++] = (char)c;
        }
    }
    buf[len++] = '"';
    buf[len] = '\0';
    return len;
}

static void append_str(line_t *l, const char *key, const char *value)
{
    append(l, ",\"%s\":", key);
    l->len = giii_measure_json_string(l->buf, sizeof(l->buf), l->len, value);
}

static void start(giii_measure_t *m, line_t *l, const char *kind)
{
    l->len = 0;
    l->buf[0] = '\0';
    int64_t t = m->platform->monotonic_us(m->platform->ctx);
    append(l, "%s{\"v\":%d", GIII_MEASURE_PREFIX, GIII_MEASURE_SCHEMA_VERSION);
    append_str(l, "suite", m->suite);
    append(l, ",\"seq\":%" PRIu32 ",\"t_us\":%" PRId64, m->seq, t);
    append_str(l, "kind", kind);
}

static void finish(giii_measure_t *m, line_t *l)
{
    append(l, "}");
    m->platform->write_line(m->platform->ctx, l->buf);
    m->seq++;
}

void giii_measure_begin(giii_measure_t *m, const giii_platform_t *platform, const char *suite)
{
    m->platform = platform;
    m->suite = suite;
    m->seq = 0;
    m->failed = 0;
}

void giii_measure_meta(giii_measure_t *m)
{
    const giii_build_info_t *info = giii_build_info();
    line_t l;
    start(m, &l, "meta");
    append_str(&l, "build_id", info->build_id);
    append_str(&l, "git_sha", info->git_sha);
    append(&l, ",\"git_dirty\":%s", info->git_dirty ? "true" : "false");
    append_str(&l, "profile", info->profile);
    append_str(&l, "board", info->board);
    append_str(&l, "idf", info->idf_version);
    append_str(&l, "toolchain_lock", info->toolchain_lock_sha256);
    finish(m, &l);
}

static void append_region(line_t *l, const char *prefix, const giii_heap_region_stats_t *r)
{
    append(l, ",\"%s_total\":%zu,\"%s_free\":%zu,\"%s_min_free\":%zu,\"%s_largest\":%zu", prefix,
           r->total_bytes, prefix, r->free_bytes, prefix, r->min_free_bytes, prefix,
           r->largest_free_block);
}

int giii_measure_memory(giii_measure_t *m, const char *label)
{
    giii_heap_stats_t stats;
    int rc = m->platform->heap_stats(m->platform->ctx, &stats);
    if (rc != 0) {
        giii_measure_result(m, "memory.read", false, label);
        return rc;
    }
    line_t l;
    start(m, &l, "memory");
    append_str(&l, "label", label);
    append_region(&l, "internal", &stats.internal);
    append_region(&l, "psram", &stats.psram);
    finish(m, &l);
    return 0;
}

size_t giii_measure_tasks(giii_measure_t *m)
{
    giii_task_stats_t tasks[24];
    size_t n = m->platform->task_stats(m->platform->ctx, tasks, sizeof(tasks) / sizeof(tasks[0]));
    for (size_t i = 0; i < n; i++) {
        line_t l;
        start(m, &l, "task");
        append_str(&l, "name", tasks[i].name);
        append(&l, ",\"stack_hwm\":%" PRIu32 ",\"prio\":%" PRIu32, tasks[i].stack_high_water_bytes,
               tasks[i].priority);
        finish(m, &l);
    }
    return n;
}

void giii_measure_value(giii_measure_t *m, const char *name, double value, const char *unit)
{
    line_t l;
    start(m, &l, "value");
    append_str(&l, "name", name);
    /* Integral values (sizes, microseconds) are printed exactly. */
    if (value < 9007199254740992.0 && value > -9007199254740992.0 &&
        value == (double)(int64_t)value) {
        append(&l, ",\"value\":%" PRId64, (int64_t)value);
    } else {
        append(&l, ",\"value\":%.9g", value);
    }
    append_str(&l, "unit", unit);
    finish(m, &l);
}

void giii_measure_result(giii_measure_t *m, const char *name, bool pass, const char *detail)
{
    if (!pass) {
        m->failed++;
    }
    line_t l;
    start(m, &l, "result");
    append_str(&l, "name", name);
    append(&l, ",\"pass\":%s", pass ? "true" : "false");
    append_str(&l, "detail", detail);
    finish(m, &l);
}

uint32_t giii_measure_end(giii_measure_t *m)
{
    line_t l;
    start(m, &l, "end");
    append(&l, ",\"records\":%" PRIu32 ",\"failed\":%" PRIu32, m->seq + 1, m->failed);
    finish(m, &l);
    return m->failed;
}
