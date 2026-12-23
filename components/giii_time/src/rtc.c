#include "giii/time/rtc.h"

giii_err_t giii_rtc_load(giii_clock_t *c, giii_i2c_dev_t *rtc)
{
    giii_rtc_time_t t;
    bool valid = false;
    giii_err_t err = giii_bm8563_get(rtc, &t, &valid);
    if (err != GIII_OK) {
        return err;
    }
    giii_civil_t cv = {.year = t.year,
                       .month = t.month,
                       .day = t.day,
                       .hour = t.hour,
                       .minute = t.minute,
                       .second = t.second};
    if (!valid || !giii_civil_valid(&cv)) {
        giii_clock_invalidate(c);
        return GIII_ERR_UNAVAILABLE;
    }
    err = giii_clock_set(c, giii_civil_to_epoch(&cv), 0, GIII_TIME_RTC);
    return err == GIII_ERR_DENIED ? GIII_OK : err; /* a fresher source already set the clock */
}

giii_err_t giii_rtc_store(const giii_clock_t *c, giii_i2c_dev_t *rtc)
{
    giii_wall_t w = giii_clock_wall(c);
    if (w.source == GIII_TIME_UNKNOWN) {
        return GIII_ERR_STATE; /* never write a time we do not know */
    }
    giii_civil_t cv;
    giii_epoch_to_civil(w.epoch_s, &cv);
    if (cv.year < 2000 || cv.year > 2199) {
        return GIII_ERR_INVALID_ARG; /* outside what the BM8563 can hold */
    }
    giii_rtc_time_t t = {.year = (uint16_t)cv.year,
                         .month = cv.month,
                         .day = cv.day,
                         .weekday = cv.weekday,
                         .hour = cv.hour,
                         .minute = cv.minute,
                         .second = cv.second};
    return giii_bm8563_set(rtc, &t);
}

giii_err_t giii_rtc_arm(giii_i2c_dev_t *rtc, const giii_wake_plan_t *plan)
{
    if (plan == NULL || !plan->any) {
        return giii_bm8563_alarm(rtc, -1, 0);
    }
    return giii_bm8563_alarm(rtc, plan->rtc_hour, plan->rtc_minute);
}
