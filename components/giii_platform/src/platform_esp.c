#include "giii/platform.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static int64_t esp_monotonic_us(void *ctx)
{
    (void)ctx;
    return esp_timer_get_time();
}

static void fill_region(uint32_t caps, giii_heap_region_stats_t *out)
{
    multi_heap_info_t info;
    heap_caps_get_info(&info, caps);
    out->free_bytes = info.total_free_bytes;
    out->total_bytes = info.total_free_bytes + info.total_allocated_bytes;
    out->min_free_bytes = info.minimum_free_bytes;
    out->largest_free_block = info.largest_free_block;
}

static int esp_heap_stats(void *ctx, giii_heap_stats_t *out)
{
    (void)ctx;
    memset(out, 0, sizeof(*out));
    fill_region(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, &out->internal);
#if CONFIG_SPIRAM
    fill_region(MALLOC_CAP_SPIRAM, &out->psram);
#endif
    return 0;
}

static size_t esp_task_stats(void *ctx, giii_task_stats_t *out, size_t max)
{
    (void)ctx;
#if CONFIG_FREERTOS_USE_TRACE_FACILITY
    UBaseType_t count = uxTaskGetNumberOfTasks();
    TaskStatus_t *status = pvPortMalloc(count * sizeof(TaskStatus_t));
    if (status == NULL) {
        return 0;
    }
    count = uxTaskGetSystemState(status, count, NULL);
    size_t n = 0;
    for (UBaseType_t i = 0; i < count && n < max; i++, n++) {
        snprintf(out[n].name, sizeof(out[n].name), "%s", status[i].pcTaskName);
        /* On ESP-IDF the high water mark is reported in bytes. */
        out[n].stack_high_water_bytes = (uint32_t)status[i].usStackHighWaterMark;
        out[n].priority = (uint32_t)status[i].uxCurrentPriority;
    }
    vPortFree(status);
    return n;
#else
    (void)out;
    (void)max;
    return 0;
#endif
}

static void esp_write_line(void *ctx, const char *line)
{
    (void)ctx;
    /* Bypass the log component so lines are never filtered or decorated. */
    printf("%s\n", line);
    fflush(stdout);
}

const giii_platform_t *giii_platform_default(void)
{
    static const giii_platform_t platform = {
        .ctx = NULL,
        .monotonic_us = esp_monotonic_us,
        .heap_stats = esp_heap_stats,
        .task_stats = esp_task_stats,
        .write_line = esp_write_line,
    };
    return &platform;
}
