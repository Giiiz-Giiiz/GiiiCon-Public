/* libFuzzer target: restoring persisted jobs from (possibly corrupt) flash, then scheduling them.
 */
#include <stddef.h>
#include <stdint.h>

#include "giii/time/jobs.h"

static int64_t s_now = 1000000;

static int64_t mono(void *ctx)
{
    (void)ctx;
    return s_now;
}

static giii_err_t run(void *ctx, const giii_job_t *job, const giii_job_run_t *info)
{
    (void)ctx;
    (void)job;
    (void)info;
    return GIII_OK;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static giii_platform_t plat = {.monotonic_us = mono};
    static giii_clock_t c;
    static giii_jobs_t js;
    giii_clock_init(&c, &plat);
    giii_clock_set(&c, 1791158400LL, 0, GIII_TIME_RTC);
    giii_jobs_init(&js, &c, run, NULL, 4);
    if (giii_jobs_load(&js, data, size) == GIII_OK) {
        s_now += 86400LL * 365 * 1000000; /* a year later: must finish quickly */
        (void)giii_jobs_tick(&js, 0xFF);
        giii_wake_plan_t p;
        giii_jobs_wake_plan(&js, NULL, &p);
        static uint8_t out[4096];
        (void)giii_jobs_save(&js, out, sizeof(out));
    }
    return 0;
}
