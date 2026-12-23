/*
 * BM8563 <-> clock (#18). The RTC keeps UTC. Its VL flag says whether it
 * kept running; if not, the clock stays GIII_TIME_UNKNOWN instead of
 * pretending a year-2000 date is "now".
 */
#pragma once

#include "giii/hal/drivers.h"
#include "giii/time/clock.h"
#include "giii/time/jobs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Boot: RTC -> clock. GIII_ERR_UNAVAILABLE when the RTC lost power (clock left unknown). */
giii_err_t giii_rtc_load(giii_clock_t *c, giii_i2c_dev_t *rtc);
/* After a trusted set (user / network): clock -> RTC. */
giii_err_t giii_rtc_store(const giii_clock_t *c, giii_i2c_dev_t *rtc);
/* Programs the RTC alarm for the wake plan, or disables it when nothing needs a wake. */
giii_err_t giii_rtc_arm(giii_i2c_dev_t *rtc, const giii_wake_plan_t *plan);

#ifdef __cplusplus
}
#endif
