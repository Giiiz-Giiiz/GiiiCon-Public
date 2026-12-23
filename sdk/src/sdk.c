#include "giii/sdk.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

#include "giii/platform.h"

uint32_t giii_sdk_runtime_version(void)
{
    return GIII_SDK_VERSION;
}

int64_t giii_time_monotonic_us(void)
{
    const giii_platform_t *p = giii_platform_default();
    return p->monotonic_us(p->ctx);
}

void giii_log(giii_log_level_t level, const char *fmt, ...)
{
    static const char tags[] = "EWID?";
    char line[256];
    size_t idx = (level >= GIII_LOG_ERROR && level <= GIII_LOG_DEBUG) ? (size_t)level : 4;
    char tag = tags[idx];
    int n = snprintf(line, sizeof(line), "[%c] app: ", tag);
    if (n < 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
    va_end(ap);
    const giii_platform_t *p = giii_platform_default();
    p->write_line(p->ctx, line);
}
