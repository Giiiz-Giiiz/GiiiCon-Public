#include "giii/hal/drivers.h"
#include "giii/platform_fake.h"
#include "giii/time/clock.h"
#include "giii/time/jobs.h"
#include "giii/time/power.h"
#include "giii/time/rtc.h"
#include "giii_test.h"

static giii_platform_fake_t s_fake;
static giii_platform_t s_plat;
static giii_clock_t s_clock;
static giii_time_change_t s_last_change;
static int s_changes;

#define T2026 1791158400LL /* 2026-10-05 00:00:00 UTC */

static void on_change(void *ctx, const giii_time_change_t *ch)
{
    (void)ctx;
    s_last_change = *ch;
    s_changes++;
}

static void setup(void)
{
    giii_platform_fake_init(&s_fake, &s_plat);
    s_fake.now_us = 5000000;
    giii_clock_init(&s_clock, &s_plat);
    s_changes = 0;
    giii_clock_listen(&s_clock, on_change, NULL);
}

static void advance_s(int64_t s)
{
    s_fake.now_us += s * 1000000;
}

/* --- civil time ---------------------------------------------------------------- */

static void test_civil(void)
{
    giii_civil_t c;
    giii_epoch_to_civil(0, &c);
    CHECK(c.year == 1970 && c.month == 1 && c.day == 1 && c.weekday == 4);
    giii_epoch_to_civil(951782400, &c); /* leap day 2000 */
    CHECK(c.year == 2000 && c.month == 2 && c.day == 29 && c.hour == 0);
    giii_epoch_to_civil(T2026 + 23 * 3600 + 59 * 60 + 58, &c);
    CHECK(c.year == 2026 && c.month == 10 && c.day == 5 && c.hour == 23 && c.minute == 59 &&
          c.second == 58 && c.weekday == 1);
    for (int64_t t = 0; t < 7000000000LL; t += 86400LL * 17 + 3601) {
        giii_epoch_to_civil(t, &c);
        CHECK(giii_civil_valid(&c));
        CHECK(giii_civil_to_epoch(&c) == t);
    }
    giii_civil_t bad = {.year = 2100, .month = 2, .day = 29};
    CHECK(!giii_civil_valid(&bad));
    bad.year = 2000;
    CHECK(giii_civil_valid(&bad));
    bad.month = 13;
    CHECK(!giii_civil_valid(&bad));
}

/* --- clock -------------------------------------------------------------------- */

static void test_clock_sources_and_events(void)
{
    setup();
    giii_wall_t w = giii_clock_wall(&s_clock);
    CHECK(w.source == GIII_TIME_UNKNOWN && w.uncertainty_s == UINT32_MAX);
    CHECK(giii_clock_set(&s_clock, T2026, 0, GIII_TIME_USER) == GIII_OK);
    CHECK(s_changes == 1 && s_last_change.new_source == GIII_TIME_USER);
    advance_s(90);
    w = giii_clock_wall(&s_clock);
    CHECK(w.epoch_s == T2026 + 90 && w.source == GIII_TIME_USER);
    /* a one-second correction is not a jump; a minute is */
    CHECK(giii_clock_set(&s_clock, T2026 + 91, 0, GIII_TIME_NETWORK) == GIII_OK);
    CHECK(s_changes == 1);
    CHECK(giii_clock_set(&s_clock, T2026 - 3600, 0, GIII_TIME_NETWORK) == GIII_OK);
    CHECK(s_changes == 2 && s_last_change.delta_s == -3691);
    /* the RTC never overrides a fresher, more trusted source */
    CHECK(giii_clock_set(&s_clock, T2026 + 999, 0, GIII_TIME_RTC) == GIII_ERR_DENIED);
    CHECK(giii_clock_wall(&s_clock).epoch_s == T2026 - 3600);
    advance_s(1000000);
    CHECK(giii_clock_wall(&s_clock).uncertainty_s == 21); /* 20 ppm of 10^6 s, rounded up */
    giii_clock_invalidate(&s_clock);
    CHECK(giii_clock_wall(&s_clock).source == GIII_TIME_UNKNOWN && s_changes == 3);
    CHECK(giii_clock_set(&s_clock, -1, 0, GIII_TIME_USER) == GIII_ERR_INVALID_ARG);

    CHECK(giii_clock_set_tz(&s_clock, 330, NULL) == GIII_OK);
    CHECK(strcmp(s_clock.tz.name, "UTC+05:30") == 0);
    CHECK(giii_clock_set_tz(&s_clock, 900, NULL) == GIII_ERR_INVALID_ARG);
    giii_clock_set_tz(&s_clock, 540, "JST");
    giii_civil_t lc;
    giii_clock_local(&s_clock, T2026 + 15 * 3600, &lc);
    CHECK(lc.day == 6 && lc.hour == 0 && strcmp(s_clock.tz.name, "JST") == 0);
}

/* --- elapsed ------------------------------------------------------------------- */

static void test_elapsed_for_pets(void)
{
    setup();
    giii_clock_set(&s_clock, T2026, 0, GIII_TIME_RTC);
    giii_checkpoint_t cp;
    giii_checkpoint_take(&s_clock, 1, &cp);
    advance_s(600);
    /* same boot: monotonic, immune to clock changes */
    giii_clock_set(&s_clock, T2026 - 86400, 0, GIII_TIME_USER);
    giii_elapsed_t e = giii_elapsed_since(&s_clock, 1, &cp, 86400 * 7);
    CHECK(e.quality == GIII_ELAPSED_EXACT && e.elapsed_s == 600 && e.flags == 0);

    /* after a reboot: wall time, with flags for everything suspicious */
    giii_clock_set(&s_clock, T2026 + 7200, 0, GIII_TIME_USER);
    e = giii_elapsed_since(&s_clock, 2, &cp, 86400 * 7);
    CHECK(e.quality == GIII_ELAPSED_WALL && e.elapsed_s == 7200 && e.flags == 0);
    giii_clock_set(&s_clock, T2026 - 50, 0, GIII_TIME_USER);
    e = giii_elapsed_since(&s_clock, 2, &cp, 86400 * 7);
    CHECK(e.elapsed_s == 0 && (e.flags & GIII_ELAPSED_BACKWARDS) &&
          e.quality == GIII_ELAPSED_UNKNOWN);
    giii_clock_set(&s_clock, T2026 + 86400 * 400, 0, GIII_TIME_USER);
    e = giii_elapsed_since(&s_clock, 2, &cp, 86400 * 7);
    CHECK((e.flags & GIII_ELAPSED_LARGE_JUMP) && e.elapsed_s == 86400 * 400);
    giii_clock_invalidate(&s_clock);
    e = giii_elapsed_since(&s_clock, 2, &cp, 86400 * 7);
    CHECK((e.flags & GIII_ELAPSED_RTC_LOST) && e.elapsed_s == 0);
    e = giii_elapsed_since(&s_clock, 2, NULL, 0);
    CHECK(e.flags & GIII_ELAPSED_NOT_SET);

    /* apply once: the new checkpoint (saved with the state) makes a re-apply see 0 */
    giii_clock_set(&s_clock, T2026 + 3600, 0, GIII_TIME_USER);
    e = giii_elapsed_since(&s_clock, 3, &cp, 0);
    CHECK(e.elapsed_s == 3600);
    giii_checkpoint_take(&s_clock, 3, &cp);
    e = giii_elapsed_since(&s_clock, 3, &cp, 0);
    CHECK(e.elapsed_s == 0);
    giii_checkpoint_t untrusted;
    giii_clock_invalidate(&s_clock);
    giii_checkpoint_take(&s_clock, 3, &untrusted);
    giii_clock_set(&s_clock, T2026 + 9000, 0, GIII_TIME_USER);
    e = giii_elapsed_since(&s_clock, 4, &untrusted, 0);
    CHECK((e.flags & GIII_ELAPSED_NOT_SET) && e.elapsed_s == 0);
}

/* --- jobs ----------------------------------------------------------------------- */

static giii_jobs_t s_js;
static giii_job_run_t s_runs[64];
static int s_nruns;
static giii_err_t s_result;
static int64_t s_run_cost_us;

static giii_err_t run_job(void *ctx, const giii_job_t *job, const giii_job_run_t *info)
{
    (void)ctx;
    (void)job;
    if (s_nruns < 64) {
        s_runs[s_nruns] = *info;
    }
    s_nruns++;
    s_fake.now_us += s_run_cost_us;
    return s_result;
}

static void jobs_setup(void)
{
    setup();
    giii_jobs_init(&s_js, &s_clock, run_job, NULL, 4);
    s_nruns = 0;
    s_result = GIII_OK;
    s_run_cost_us = 0;
}

static giii_job_spec_t every(int64_t interval, uint8_t late)
{
    giii_job_spec_t s;
    memset(&s, 0, sizeof(s));
    (void)snprintf(s.name, sizeof(s.name), "feed");
    s.trigger = GIII_JOB_EVERY;
    s.late = late;
    s.interval_s = interval;
    s.window_s = 120;
    s.max_catch_up = 4;
    s.wake = true;
    return s;
}

static void test_jobs_missed_runs_are_bounded(void)
{
    jobs_setup();
    giii_clock_set(&s_clock, T2026, 0, GIII_TIME_RTC);
    giii_job_spec_t s = every(3600, GIII_LATE_RUN_ONCE);
    uint16_t once, skip, catchup;
    char why[96];
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.pet", &s, &once, why, sizeof(why)) == GIII_OK);
    s.late = GIII_LATE_SKIP;
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.pet", &s, &skip, why, sizeof(why)) == GIII_OK);
    s.late = GIII_LATE_CATCH_UP;
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.pet", &s, &catchup, why, sizeof(why)) == GIII_OK);
    CHECK(giii_jobs_tick(&s_js, 0) == 0);
    advance_s(3600);
    CHECK(giii_jobs_tick(&s_js, 0) == 3); /* each on time once */
    /* ten days in a drawer */
    s_nruns = 0;
    advance_s(86400 * 10 + 1800);
    CHECK(giii_jobs_tick(&s_js, 0) == 1 + 0 + 4);
    CHECK(s_runs[0].job == once && s_runs[0].missed == 239 && s_runs[0].late);
    CHECK(giii_jobs_get(&s_js, skip)->skipped ==
          240); /* the latest run is 30 min late: dropped too */
    CHECK(s_runs[1].job == catchup && s_runs[1].count == 4 && s_runs[1].missed == 236 &&
          s_runs[4].index == 3);
    CHECK(s_runs[1].scheduled_epoch_s < s_runs[4].scheduled_epoch_s);
    int64_t now = giii_clock_wall(&s_clock).epoch_s;
    CHECK(giii_jobs_get(&s_js, once)->next_epoch_s > now);
    CHECK(giii_jobs_get(&s_js, once)->next_epoch_s - now <= 3600);
    CHECK(giii_jobs_tick(&s_js, 0) == 0); /* nothing replays */
    /* a run inside the window is still on time for SKIP */
    s_nruns = 0;
    advance_s(1800 + 60);
    CHECK(giii_jobs_tick(&s_js, 0) == 3);
    CHECK(!s_runs[0].late);
}

static void test_jobs_clock_changes(void)
{
    jobs_setup();
    uint16_t id;
    giii_job_spec_t s = every(3600, GIII_LATE_RUN_ONCE);
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.a", &s, &id, NULL, 0) == GIII_OK);
    advance_s(7200);
    CHECK(giii_jobs_tick(&s_js, 0) == 0); /* wall time unknown: held, never guessed */
    CHECK(s_js.deferred_untrusted > 0);
    giii_clock_set(&s_clock, T2026, 0, GIII_TIME_USER);
    giii_jobs_get(&s_js, id); /* next was computed from an unknown clock (~1970) */
    CHECK(giii_jobs_tick(&s_js, 0) == 1);
    CHECK(s_runs[0].missed > 400000); /* computed, not replayed */
    /* the owner sets the clock back by a week: the job keeps an hourly rhythm */
    giii_time_change_t ch = {.old_epoch_s = T2026, .new_epoch_s = T2026 - 7 * 86400};
    giii_clock_set(&s_clock, T2026 - 7 * 86400, 0, GIII_TIME_USER);
    giii_jobs_time_changed(&s_js, &ch);
    CHECK(giii_jobs_get(&s_js, id)->next_epoch_s == T2026 - 7 * 86400 + 3600);
    advance_s(3600);
    CHECK(giii_jobs_tick(&s_js, 0) == 1);
}

static void test_jobs_triggers_conditions_and_limits(void)
{
    jobs_setup();
    giii_clock_set(&s_clock, T2026, 0, GIII_TIME_RTC);
    char why[96];
    giii_job_spec_t s;
    memset(&s, 0, sizeof(s));
    (void)snprintf(s.name, sizeof(s.name), "x");
    s.late = GIII_LATE_RUN_ONCE;
    s.trigger = GIII_JOB_EVERY;
    s.interval_s = 10;
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.a", &s, NULL, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK_CONTAINS(why, "not polling");
    s.trigger = GIII_JOB_AT;
    s.at_epoch_s = T2026 + 60;
    uint16_t at;
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.a", &s, &at, why, sizeof(why)) == GIII_OK);
    s.trigger = GIII_JOB_AFTER;
    s.delay_ms = 1500;
    uint16_t after;
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.a", &s, &after, why, sizeof(why)) == GIII_OK);
    s.trigger = GIII_JOB_ON_EVENT;
    s.event = GIII_JOBEV_CHARGER_ON;
    uint16_t ev;
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.a", &s, &ev, why, sizeof(why)) == GIII_OK);
    s.trigger = GIII_JOB_EVERY;
    s.interval_s = 600;
    s.conditions = GIII_JOB_NEEDS_CHARGING;
    uint16_t charging;
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.a", &s, &charging, why, sizeof(why)) == GIII_OK);
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.a", &s, NULL, why, sizeof(why)) == GIII_ERR_QUOTA);

    s_fake.now_us += 1600000;
    CHECK(giii_jobs_tick(&s_js, 0) == 1 && s_runs[0].job == after);
    CHECK(giii_jobs_get(&s_js, after) == NULL);
    advance_s(60);
    CHECK(giii_jobs_tick(&s_js, 0) == 1 && s_runs[1].job == at);
    CHECK(giii_jobs_get(&s_js, at) == NULL);
    CHECK(giii_jobs_event(&s_js, GIII_JOBEV_NETWORK_UP, 0) == 0);
    CHECK(giii_jobs_event(&s_js, GIII_JOBEV_CHARGER_ON, 0) == 1);
    advance_s(600);
    CHECK(giii_jobs_tick(&s_js, 0) == 0); /* needs charging */
    CHECK(giii_jobs_tick(&s_js, GIII_JOB_NEEDS_CHARGING) == 1);

    /* budget overruns and failures disable a job, visibly */
    s_run_cost_us = 2000000;
    for (int i = 0; i < 3; i++) {
        giii_jobs_event(&s_js, GIII_JOBEV_CHARGER_ON, 0);
    }
    CHECK(giii_jobs_get(&s_js, ev)->overruns == 3 && giii_jobs_get(&s_js, ev)->disabled);
    CHECK(giii_jobs_event(&s_js, GIII_JOBEV_CHARGER_ON, 0) == 0);
    s_run_cost_us = 0;
    s_result = GIII_ERR_IO;
    for (int i = 0; i < 5; i++) {
        advance_s(600);
        giii_jobs_tick(&s_js, GIII_JOB_NEEDS_CHARGING);
    }
    CHECK(giii_jobs_get(&s_js, charging)->disabled &&
          giii_jobs_get(&s_js, charging)->failures == 5);
}

static void test_jobs_owner_control_and_lifecycle(void)
{
    jobs_setup();
    giii_clock_set(&s_clock, T2026, 0, GIII_TIME_RTC);
    giii_job_spec_t s = every(3600, GIII_LATE_RUN_ONCE);
    uint16_t a, b;
    giii_jobs_add(&s_js, 1, "dev.t.a", &s, &a, NULL, 0);
    s.persistent = true;
    giii_jobs_add(&s_js, 1, "dev.t.a", &s, &b, NULL, 0);
    CHECK(giii_jobs_cancel(&s_js, "dev.t.other", a) == GIII_ERR_DENIED);
    /* the owner stops background execution */
    CHECK(giii_jobs_block(&s_js, "dev.t.a", true) == GIII_OK);
    advance_s(3600);
    CHECK(giii_jobs_tick(&s_js, 0) == 0);
    char why[96];
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.a", &s, NULL, why, sizeof(why)) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "stopped by the owner");
    giii_wake_plan_t plan;
    giii_jobs_wake_plan(&s_js, NULL, &plan);
    CHECK(!plan.any); /* a blocked app cannot wake the device */
    giii_jobs_block(&s_js, "dev.t.a", false);
    CHECK(giii_jobs_tick(&s_js, 0) == 2);
    giii_jobs_owner_exit(&s_js, 1);
    CHECK(giii_jobs_get(&s_js, a) == NULL);
    CHECK(giii_jobs_get(&s_js, b) != NULL && giii_jobs_get(&s_js, b)->owner == GIII_OWNER_NONE);
    giii_jobs_owner_start(&s_js, 5, "dev.t.a");
    CHECK(giii_jobs_get(&s_js, b)->owner == 5);
}

static void test_wake_plan(void)
{
    jobs_setup();
    giii_clock_set(&s_clock, T2026 + 30, 0, GIII_TIME_RTC);
    giii_job_spec_t s = every(3600, GIII_LATE_RUN_ONCE);
    s.at_epoch_s = T2026 + 150; /* 00:02:30 */
    uint16_t first;
    giii_jobs_add(&s_js, 1, "dev.t.pet", &s, &first, NULL, 0);
    s.at_epoch_s = T2026 + 170; /* same minute: served by the same wake */
    giii_jobs_add(&s_js, 2, "dev.t.clock", &s, NULL, NULL, 0);
    s.at_epoch_s = T2026 + 100;
    s.wake = false; /* earlier, but does not need to wake the device */
    giii_jobs_add(&s_js, 3, "dev.t.music", &s, NULL, NULL, 0);
    giii_wake_plan_t p;
    giii_tz_t utc = {0, "UTC"};
    giii_jobs_wake_plan(&s_js, &utc, &p);
    CHECK(p.any && p.epoch_s == T2026 + 150 && p.job == first && p.count == 2);
    CHECK(strcmp(p.app, "dev.t.pet") == 0);
    CHECK(p.rtc_epoch_s == T2026 + 120 && p.rtc_hour == 0 && p.rtc_minute == 2);
    CHECK(p.rtc_epoch_s <= p.epoch_s); /* never late */
    giii_tz_t jst = {540, "JST"};
    giii_jobs_wake_plan(&s_js, &jst, &p);
    CHECK(p.rtc_hour == 9 && p.rtc_minute == 2);
    giii_clock_invalidate(&s_clock);
    giii_jobs_wake_plan(&s_js, &utc, &p);
    CHECK(!p.any);
}

static void test_jobs_persistence(void)
{
    jobs_setup();
    giii_clock_set(&s_clock, T2026, 0, GIII_TIME_RTC);
    giii_job_spec_t s = every(7200, GIII_LATE_CATCH_UP);
    s.persistent = true;
    giii_jobs_add(&s_js, 1, "dev.t.pet", &s, NULL, NULL, 0);
    s.persistent = false;
    giii_jobs_add(&s_js, 1, "dev.t.pet", &s, NULL, NULL, 0);
    s.trigger = GIII_JOB_AFTER;
    s.delay_ms = 90000;
    s.persistent = true;
    giii_jobs_add(&s_js, 1, "dev.t.egg", &s, NULL, NULL, 0);
    static uint8_t buf[1024];
    size_t n = giii_jobs_save(&s_js, buf, sizeof(buf));
    CHECK(n > 0);
    CHECK(giii_jobs_save(&s_js, buf, 20) == 0);
    giii_jobs_t restored;
    giii_jobs_init(&restored, &s_clock, run_job, NULL, 4);
    CHECK(giii_jobs_load(&restored, buf, n) == GIII_OK);
    int count = 0;
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        if (restored.jobs[i].used) {
            count++;
            CHECK(restored.jobs[i].owner == GIII_OWNER_NONE);
            if (restored.jobs[i].spec.trigger == GIII_JOB_AFTER) {
                CHECK(restored.jobs[i].next_epoch_s == T2026 + 90 &&
                      restored.jobs[i].due_mono_us == 0);
            } else {
                CHECK(restored.jobs[i].next_epoch_s == T2026 + 7200 &&
                      restored.jobs[i].spec.max_catch_up == 4);
            }
        }
    }
    CHECK(count == 2);
    /* after "reboot" the persisted AFTER job fires from wall time */
    s_nruns = 0;
    advance_s(91);
    CHECK(giii_jobs_tick(&restored, 0) == 1);
    for (size_t i = 0; i < n; i++) {
        for (int bit = 0; bit < 8; bit += 3) {
            buf[i] ^= (uint8_t)(1u << bit);
            giii_jobs_t junk;
            giii_jobs_init(&junk, &s_clock, run_job, NULL, 4);
            CHECK(giii_jobs_load(&junk, buf, n) == GIII_ERR_CORRUPT);
            buf[i] ^= (uint8_t)(1u << bit);
        }
    }
    CHECK(giii_jobs_load(&restored, buf, n - 1) == GIII_ERR_CORRUPT);
}

/* --- power --------------------------------------------------------------------------- */

static void test_power_idle_and_locks(void)
{
    giii_power_t pm;
    int64_t t = 0;
    giii_power_init(&pm, t);
    giii_power_policy_t p;
    giii_power_policy_default(&p);
    p.deep_after_s = 120;
    char why[96];
    CHECK(giii_power_set_policy(&pm, &p, why, sizeof(why)) == GIII_OK);
    CHECK(giii_power_tick(&pm, t += 29000000, NULL) == 0);
    CHECK(giii_power_tick(&pm, t += 1000000, NULL) == GIII_PWR_ACT_DIM);
    CHECK(giii_power_activity(&pm, t) == GIII_PWR_ACT_SCREEN_ON && pm.state == GIII_PWR_ACTIVE);
    CHECK(giii_power_tick(&pm, t += 60000000, NULL) ==
          (GIII_PWR_ACT_DIM | GIII_PWR_ACT_SCREEN_OFF));
    CHECK(giii_power_tick(&pm, t += 5000000, NULL) == GIII_PWR_ACT_LIGHT_SLEEP);

    uint16_t music;
    CHECK(giii_power_lock(&pm, 4, GIII_LOCK_AWAKE, "music", t, &music) == GIII_OK);
    CHECK(giii_power_tick(&pm, t += 1000000, NULL) == 0);
    CHECK(pm.sleeps_blocked > 0);
    CHECK(giii_power_unlock(&pm, 5, music, t) == GIII_ERR_DENIED);
    CHECK(giii_power_tick(&pm, t += 120000000, NULL) == 0); /* not even deep sleep */
    CHECK(giii_power_unlock(&pm, 4, music, t) == GIII_OK);
    CHECK(giii_power_unlock(&pm, 4, music, t) == GIII_ERR_STALE_HANDLE);
    CHECK(giii_power_usage_of(&pm, 4)->held_us[GIII_LOCK_AWAKE] == 121000000);
    uint16_t ble;
    giii_power_lock(&pm, 6, GIII_LOCK_NO_DEEP, "ble", t, &ble);
    CHECK(giii_power_tick(&pm, t += 1000000, NULL) == GIII_PWR_ACT_LIGHT_SLEEP);
    CHECK(giii_power_release_owner(&pm, 6, t) == 1);
    CHECK(giii_power_tick(&pm, t += 1000000, NULL) == GIII_PWR_ACT_DEEP_SLEEP);
    giii_power_woke(&pm, GIII_WAKE_REASON_RTC, t += 3600000000LL, T2026);
    CHECK(pm.state == GIII_PWR_SCREEN_OFF && pm.wake_count == 1);
    CHECK(pm.wakes[0].reason == GIII_WAKE_REASON_RTC);
    giii_power_woke(&pm, GIII_WAKE_REASON_INPUT, t, T2026);
    CHECK(pm.state == GIII_PWR_ACTIVE);

    uint16_t video;
    giii_power_lock(&pm, 7, GIII_LOCK_SCREEN, "video", t, &video);
    CHECK(giii_power_tick(&pm, t += 600000000, NULL) == 0 && pm.state == GIII_PWR_ACTIVE);
    CHECK(giii_power_lock(&pm, 7, 9, "x", t, &video) == GIII_ERR_INVALID_ARG);

    giii_power_policy_t badp = p;
    badp.critical_percent = 1;
    CHECK(giii_power_policy_check(&badp, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    badp = p;
    badp.off_after_s = 20; /* before dimming */
    CHECK(giii_power_policy_check(&badp, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    badp = p;
    badp.dim_level = 0;
    CHECK(giii_power_set_policy(&pm, &badp, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK(pm.policy.dim_level == p.dim_level); /* refused settings change nothing */
}

static void test_power_battery(void)
{
    giii_power_t pm;
    int64_t t = 0;
    giii_power_init(&pm, t);
    giii_battery_t b = {.mv = 3900, .percent = 60, .present = true, .vbus = true};
    CHECK(giii_power_tick(&pm, t, &b) == 0);
    b.vbus = false;
    CHECK(giii_power_tick(&pm, t += 1000, &b) & GIII_PWR_ACT_VBUS_LOST);
    b.percent = 14;
    CHECK(giii_power_tick(&pm, t += 1000, &b) & GIII_PWR_ACT_WARN_LOW);
    CHECK((giii_power_tick(&pm, t += 1000, &b) & GIII_PWR_ACT_WARN_LOW) == 0); /* once */
    b.percent = 5;
    uint32_t a = giii_power_tick(&pm, t += 1000, &b);
    CHECK((a & GIII_PWR_ACT_SAVE_NOW) && (a & GIII_PWR_ACT_BLOCK_UPDATES));
    uint16_t save;
    giii_power_lock(&pm, 3, GIII_LOCK_CRITICAL_IO, "save", t, &save);
    CHECK((giii_power_tick(&pm, t += 25000000, &b) & GIII_PWR_ACT_SHUTDOWN) == 0); /* save runs */
    CHECK(giii_power_tick(&pm, t += 20000000, &b) & GIII_PWR_ACT_SHUTDOWN); /* but not forever */
    CHECK(pm.state == GIII_PWR_SHUTDOWN);

    giii_power_init(&pm, t);
    b = (giii_battery_t){.mv = 3300, .percent = -1, .present = true, .vbus = false};
    CHECK(giii_power_tick(&pm, t, &b) &
          GIII_PWR_ACT_SAVE_NOW); /* voltage when the gauge is unknown */
    b.vbus = true;
    a = giii_power_tick(&pm, t += 1000000, &b);
    CHECK((a & GIII_PWR_ACT_ALLOW_UPDATES) && (a & GIII_PWR_ACT_VBUS_ON) && !pm.critical);
    CHECK((giii_power_tick(&pm, t += 60000000, &b) & GIII_PWR_ACT_SHUTDOWN) == 0);

    giii_power_init(&pm, t);
    b = (giii_battery_t){.mv = 0, .percent = -1, .present = false, .vbus = true};
    CHECK(giii_power_tick(&pm, t, &b) == 0); /* USB only, no battery */
}

/* --- RTC glue ----------------------------------------------------------------------------- */

static void test_rtc_glue(void)
{
    setup();
    giii_i2c_fake_t f;
    giii_i2c_bus_t bus;
    giii_i2c_fake_init(&f, &bus);
    giii_i2c_fake_dev_t *chip = giii_i2c_fake_add(&f, GIII_BM8563_ADDR);
    giii_i2c_dev_t rtc;
    giii_i2c_dev_init(&rtc, &bus, "rtc", GIII_BM8563_ADDR);
    chip->regs[0x02] = 0x80; /* VL: the RTC lost power */
    CHECK(giii_rtc_load(&s_clock, &rtc) == GIII_ERR_UNAVAILABLE);
    CHECK(giii_clock_wall(&s_clock).source == GIII_TIME_UNKNOWN);
    CHECK(giii_rtc_store(&s_clock, &rtc) == GIII_ERR_STATE);
    giii_clock_set(&s_clock, T2026 + 12 * 3600 + 34 * 60 + 56, 0, GIII_TIME_USER);
    CHECK(giii_rtc_store(&s_clock, &rtc) == GIII_OK);
    CHECK(chip->regs[0x02] == 0x56 && chip->regs[0x03] == 0x34 && chip->regs[0x04] == 0x12);

    giii_clock_t fresh;
    giii_clock_init(&fresh, &s_plat);
    CHECK(giii_rtc_load(&fresh, &rtc) == GIII_OK);
    giii_wall_t w = giii_clock_wall(&fresh);
    CHECK(w.source == GIII_TIME_RTC && w.epoch_s == T2026 + 12 * 3600 + 34 * 60 + 56);

    giii_wake_plan_t plan = {.any = true, .rtc_hour = 7, .rtc_minute = 45};
    CHECK(giii_rtc_arm(&rtc, &plan) == GIII_OK);
    CHECK(chip->regs[0x09] == 0x45 && chip->regs[0x0A] == 0x07);
    plan.any = false;
    CHECK(giii_rtc_arm(&rtc, &plan) == GIII_OK && chip->regs[0x09] == 0x80);
}

/* --- timezones with daylight saving time ------------------------------------------- */

#define US "EST5EDT,M3.2.0,M11.1.0"
#define EU "CET-1CEST,M3.5.0,M10.5.0/3"
#define AU "AEST-10AEDT,M10.1.0,M4.1.0/3"

static int64_t utc(int y, int mo, int d, int h, int mi, int s)
{
    giii_civil_t c = {.year = y, .month = (uint8_t)mo, .day = (uint8_t)d};
    c.hour = (uint8_t)h;
    c.minute = (uint8_t)mi;
    c.second = (uint8_t)s;
    return giii_civil_to_epoch(&c);
}

static giii_tzrule_t parse_ok(const char *s)
{
    giii_tzrule_t tz;
    CHECK(giii_tz_parse(s, &tz) == GIII_TZ_OK);
    return tz;
}

/* The offset is `before` up to the second before `t` and `after` from `t` on. */
static void check_switch(const giii_tzrule_t *tz, int64_t t, int32_t before, int32_t after)
{
    CHECK(giii_tz_offset_at(tz, t - 1, NULL) == before);
    CHECK(giii_tz_offset_at(tz, t, NULL) == after);
    CHECK(giii_tz_offset_at(tz, t + 86400 * 20, NULL) == after);
}

static void test_tz_parse(void)
{
    giii_tzrule_t tz = parse_ok("JST-9");
    CHECK(!tz.dst && tz.std_off_s == 9 * 3600 && strcmp(tz.std_name, "JST") == 0);
    tz = parse_ok(US);
    CHECK(tz.dst && tz.std_off_s == -5 * 3600 && tz.dst_off_s == -4 * 3600);
    CHECK(strcmp(tz.std_name, "EST") == 0 && strcmp(tz.dst_name, "EDT") == 0);
    CHECK(tz.start.kind == GIII_TZ_DATE_MONTH && tz.start.month == 3 && tz.start.week == 2 &&
          tz.start.wday == 0 && tz.start.time_s == 7200); /* 02:00 by default */
    CHECK(tz.end.month == 11 && tz.end.week == 1);
    tz = parse_ok(EU);
    CHECK(tz.std_off_s == 3600 && tz.dst_off_s == 7200 && tz.end.time_s == 3 * 3600);
    tz = parse_ok("<+0330>-3:30");
    CHECK(!tz.dst && tz.std_off_s == 12600 && strcmp(tz.std_name, "+0330") == 0);
    tz = parse_ok("<-03>3");
    CHECK(tz.std_off_s == -3 * 3600);
    tz = parse_ok("<+1030>-10:30<+11>-11,M10.1.0,M4.1.0"); /* Lord Howe: a 30 minute shift */
    CHECK(tz.std_off_s == 37800 && tz.dst_off_s == 39600);
    tz = parse_ok("XXX0YYY1:30:15,J60/-1:30,300/167");
    CHECK(tz.dst_off_s == -(3600 + 30 * 60 + 15) && tz.start.kind == GIII_TZ_DATE_JULIAN1 &&
          tz.start.yday == 60 && tz.start.time_s == -5400 && tz.end.kind == GIII_TZ_DATE_JULIAN0 &&
          tz.end.yday == 300 && tz.end.time_s == 167 * 3600);

    static const struct {
        const char *s;
        giii_tz_err_t err;
    } k_bad[] = {
        {"", GIII_TZ_ERR_EMPTY},
        {NULL, GIII_TZ_ERR_EMPTY},
        {"EST", GIII_TZ_ERR_BAD_OFFSET},
        {"ES5", GIII_TZ_ERR_BAD_NAME},
        {"<+3>-3", GIII_TZ_ERR_BAD_NAME},
        {"<abc-3", GIII_TZ_ERR_BAD_NAME},
        {"JST-9x", GIII_TZ_ERR_BAD_NAME},
        {"JST-9:5", GIII_TZ_ERR_BAD_OFFSET},
        {"JST-123", GIII_TZ_ERR_BAD_OFFSET},
        {"JST-15", GIII_TZ_ERR_OFFSET_RANGE},
        {"JST13", GIII_TZ_ERR_OFFSET_RANGE},
        {"JST-9:60", GIII_TZ_ERR_OFFSET_RANGE},
        {"EST5EDT", GIII_TZ_ERR_NO_RULE},
        {"EST5EDT,M3.2.0", GIII_TZ_ERR_NO_RULE},
        {"JST-9,M3.2.0,M11.1.0", GIII_TZ_ERR_TRAILING},
        {"EST5EDT,M3.2.0,M11.1.0,", GIII_TZ_ERR_TRAILING},
        {"EST5EDT,M3.2.0,M11.1.0 ", GIII_TZ_ERR_TRAILING},
        {"EST5EDT,M3.2.0,M11.1.0/2x", GIII_TZ_ERR_TRAILING},
        {"EST5EDT,Mx,M11.1.0", GIII_TZ_ERR_BAD_RULE},
        {"EST5EDT,M3.2,M11.1.0", GIII_TZ_ERR_BAD_RULE},
        {"EST5EDT,M3.2.0/,M11.1.0", GIII_TZ_ERR_BAD_RULE},
        {"EST5EDT,J,M11.1.0", GIII_TZ_ERR_BAD_RULE},
        {"EST5EDT,M13.2.0,M11.1.0", GIII_TZ_ERR_RULE_RANGE},
        {"EST5EDT,M3.0.0,M11.1.0", GIII_TZ_ERR_RULE_RANGE},
        {"EST5EDT,M3.6.0,M11.1.0", GIII_TZ_ERR_RULE_RANGE},
        {"EST5EDT,M3.2.7,M11.1.0", GIII_TZ_ERR_RULE_RANGE},
        {"EST5EDT,J0,M11.1.0", GIII_TZ_ERR_RULE_RANGE},
        {"EST5EDT,J366,M11.1.0", GIII_TZ_ERR_RULE_RANGE},
        {"EST5EDT,366,M11.1.0", GIII_TZ_ERR_RULE_RANGE},
        {"EST5EDT,M3.2.0/168,M11.1.0", GIII_TZ_ERR_RULE_RANGE},
        {"EST5EDT,M3.2.0/1:99,M11.1.0", GIII_TZ_ERR_RULE_RANGE},
    };
    for (size_t i = 0; i < sizeof(k_bad) / sizeof(k_bad[0]); i++) {
        giii_tzrule_t keep = parse_ok("JST-9");
        giii_tzrule_t out = keep;
        giii_tz_err_t err = giii_tz_parse(k_bad[i].s, &out);
        if (err != k_bad[i].err) {
            fprintf(stderr, "tz \"%s\": %s, wanted %s\n", k_bad[i].s ? k_bad[i].s : "(null)",
                    giii_tz_err_name(err), giii_tz_err_name(k_bad[i].err));
            giii_test_failures++;
        }
        CHECK(memcmp(&out, &keep, sizeof(out)) == 0); /* untouched on error */
    }
    char longs[200];
    memset(longs, 'A', sizeof(longs));
    longs[sizeof(longs) - 1] = '\0';
    CHECK(giii_tz_parse(longs, &tz) == GIII_TZ_ERR_TOO_LONG);
    CHECK(strcmp(giii_tz_err_name(GIII_TZ_ERR_NO_RULE), "no_rule") == 0);
}

static void test_tz_offsets_around_switches(void)
{
    giii_tzrule_t us = parse_ok(US);
    const int32_t est = -5 * 3600, edt = -4 * 3600;
    /* second Sunday of March 02:00 EST = 07:00 UTC; first Sunday of November 02:00 EDT = 06:00 */
    static const int k_us[][4] = {{2021, 3, 14, 7}, {2021, 11, 7, 6}, {2024, 3, 10, 7},
                                  {2024, 11, 3, 6}, {2026, 3, 8, 7},  {2026, 11, 1, 6}};
    for (int i = 0; i < 6; i++) {
        int64_t t = utc(k_us[i][0], k_us[i][1], k_us[i][2], k_us[i][3], 0, 0);
        check_switch(&us, t, i % 2 == 0 ? est : edt, i % 2 == 0 ? edt : est);
    }
    bool dst;
    CHECK(giii_tz_offset_at(&us, utc(2026, 7, 1, 0, 0, 0), &dst) == edt && dst);
    CHECK(giii_tz_offset_at(&us, utc(2026, 1, 1, 0, 0, 0), &dst) == est && !dst);

    /* EU: last Sunday of March 01:00 UTC; last Sunday of October 03:00 CEST = 01:00 UTC */
    giii_tzrule_t eu = parse_ok(EU);
    static const int k_eu[][3] = {{2021, 3, 28},  {2021, 10, 31}, {2024, 3, 31},
                                  {2024, 10, 27}, {2026, 3, 29},  {2026, 10, 25}};
    for (int i = 0; i < 6; i++) {
        int64_t t = utc(k_eu[i][0], k_eu[i][1], k_eu[i][2], 1, 0, 0);
        check_switch(&eu, t, i % 2 == 0 ? 3600 : 7200, i % 2 == 0 ? 7200 : 3600);
    }

    /* southern hemisphere: DST starts in October and ends in April, so it spans New Year */
    giii_tzrule_t au = parse_ok(AU);
    check_switch(&au, utc(2024, 4, 6, 16, 0, 0), 11 * 3600, 10 * 3600);  /* Apr 7 03:00 AEDT */
    check_switch(&au, utc(2024, 10, 5, 16, 0, 0), 10 * 3600, 11 * 3600); /* Oct 6 02:00 AEST */
    check_switch(&au, utc(2026, 4, 4, 16, 0, 0), 11 * 3600, 10 * 3600);
    check_switch(&au, utc(2026, 10, 3, 16, 0, 0), 10 * 3600, 11 * 3600);
    CHECK(giii_tz_offset_at(&au, utc(2026, 1, 1, 0, 0, 0), NULL) == 11 * 3600);
    CHECK(giii_tz_offset_at(&au, utc(2026, 7, 1, 0, 0, 0), NULL) == 10 * 3600);

    /* Jn never counts February 29; n does. Both are 0:00 UTC based here (offset 0). */
    giii_tzrule_t j = parse_ok("XXX0YYY,J60,J300");
    check_switch(&j, utc(2023, 3, 1, 2, 0, 0), 0, 3600);
    check_switch(&j, utc(2024, 3, 1, 2, 0, 0), 0, 3600);
    giii_tzrule_t n = parse_ok("XXX0YYY,59,300");
    check_switch(&n, utc(2023, 3, 1, 2, 0, 0), 0, 3600);
    check_switch(&n, utc(2024, 2, 29, 2, 0, 0), 0, 3600);
    /* a rule time past midnight and one before it still land on the right day */
    giii_tzrule_t odd = parse_ok("XXX0YYY,M3.2.0/-1,M11.1.0/50");
    check_switch(&odd, utc(2026, 3, 7, 23, 0, 0), 0, 3600);
    check_switch(&odd, utc(2026, 11, 3, 1, 0, 0), 3600, 0); /* Nov 1 + 50 h = Nov 3 02:00 CDT */

    /* a fixed offset is a fixed offset */
    giii_tzrule_t jst = parse_ok("JST-9");
    CHECK(giii_tz_offset_at(&jst, utc(2026, 7, 1, 0, 0, 0), &dst) == 9 * 3600 && !dst);
}

static void test_tz_local_to_utc(void)
{
    giii_tzrule_t us = parse_ok(US);
    int64_t u;
    /* spring forward 2026-03-08: 02:00..03:00 does not exist */
    CHECK(giii_tz_local_to_utc(&us, utc(2026, 3, 8, 1, 59, 59), &u) == GIII_TZ_UNIQUE);
    CHECK(u == utc(2026, 3, 8, 6, 59, 59));
    CHECK(giii_tz_local_to_utc(&us, utc(2026, 3, 8, 2, 0, 0), &u) == GIII_TZ_GAP);
    CHECK(u == utc(2026, 3, 8, 7, 0, 0)); /* the end of the gap: 03:00 EDT */
    CHECK(giii_tz_local_to_utc(&us, utc(2026, 3, 8, 2, 30, 0), &u) == GIII_TZ_GAP);
    CHECK(u == utc(2026, 3, 8, 7, 0, 0));
    CHECK(giii_tz_local_to_utc(&us, utc(2026, 3, 8, 2, 59, 59), &u) == GIII_TZ_GAP);
    CHECK(u == utc(2026, 3, 8, 7, 0, 0));
    CHECK(giii_tz_local_to_utc(&us, utc(2026, 3, 8, 3, 0, 0), &u) == GIII_TZ_UNIQUE);
    CHECK(u == utc(2026, 3, 8, 7, 0, 0));
    /* fall back 2026-11-01: 01:00..02:00 happens twice; the first one is chosen */
    CHECK(giii_tz_local_to_utc(&us, utc(2026, 11, 1, 0, 59, 59), &u) == GIII_TZ_UNIQUE);
    CHECK(u == utc(2026, 11, 1, 4, 59, 59));
    CHECK(giii_tz_local_to_utc(&us, utc(2026, 11, 1, 1, 0, 0), &u) == GIII_TZ_OVERLAP);
    CHECK(u == utc(2026, 11, 1, 5, 0, 0));
    CHECK(giii_tz_local_to_utc(&us, utc(2026, 11, 1, 1, 30, 0), &u) == GIII_TZ_OVERLAP);
    CHECK(u == utc(2026, 11, 1, 5, 30, 0));
    CHECK(giii_tz_local_to_utc(&us, utc(2026, 11, 1, 2, 0, 0), &u) == GIII_TZ_UNIQUE);
    CHECK(u == utc(2026, 11, 1, 7, 0, 0));
    /* southern hemisphere, switches at 02:00 and 03:00 local */
    giii_tzrule_t au = parse_ok(AU);
    CHECK(giii_tz_local_to_utc(&au, utc(2026, 10, 4, 2, 30, 0), &u) == GIII_TZ_GAP);
    CHECK(u == utc(2026, 10, 3, 16, 0, 0));
    CHECK(giii_tz_local_to_utc(&au, utc(2026, 4, 5, 2, 30, 0), &u) == GIII_TZ_OVERLAP);
    CHECK(u == utc(2026, 4, 4, 15, 30, 0)); /* AEDT, the first 02:30 */
    /* a fixed zone has neither */
    giii_tzrule_t jst = parse_ok("JST-9");
    CHECK(giii_tz_local_to_utc(&jst, utc(2026, 3, 8, 2, 30, 0), &u) == GIII_TZ_UNIQUE);
    CHECK(u == utc(2026, 3, 7, 17, 30, 0));

    /* every instant maps back to itself, or to the first of its two readings */
    giii_tzrule_t zones[3] = {us, parse_ok(EU), au};
    for (int z = 0; z < 3; z++) {
        int64_t prev_local_u = 0;
        for (int64_t t = utc(2024, 1, 1, 0, 0, 0); t < utc(2027, 1, 1, 0, 0, 0); t += 1799) {
            int32_t off = giii_tz_offset_at(&zones[z], t, NULL);
            giii_tz_fold_t f = giii_tz_local_to_utc(&zones[z], t + off, &u);
            CHECK(f != GIII_TZ_GAP);
            CHECK(f == GIII_TZ_UNIQUE ? u == t : (u == t || u == t - 3600));
        }
        /* a local clock that only moves forward gets instants that never go back */
        for (int64_t l = utc(2026, 1, 1, 0, 0, 0); l < utc(2026, 12, 31, 0, 0, 0); l += 601) {
            (void)giii_tz_local_to_utc(&zones[z], l, &u);
            CHECK(u >= prev_local_u);
            prev_local_u = u;
        }
    }
}

static void test_clock_posix_tz_and_zone_events(void)
{
    setup();
    giii_clock_set(&s_clock, utc(2026, 3, 29, 0, 59, 0), 0, GIII_TIME_USER);
    int before = s_changes;
    CHECK(giii_clock_set_tz_posix(&s_clock, "x1") == GIII_TZ_ERR_BAD_NAME);
    CHECK(giii_clock_set_tz_posix(&s_clock, "CET-1CEST") == GIII_TZ_ERR_NO_RULE);
    CHECK(s_changes == before && strcmp(s_clock.tz.name, "UTC") == 0); /* unchanged */
    CHECK(giii_clock_set_tz_posix(&s_clock, EU) == GIII_TZ_OK);
    CHECK(s_changes == before + 1 && s_last_change.kind == GIII_TIME_CHANGE_ZONE &&
          s_last_change.old_offset_s == 0 && s_last_change.new_offset_s == 3600 &&
          s_last_change.delta_s == 0);
    CHECK(strcmp(s_clock.tz.name, "CET") == 0 && s_clock.tz.offset_min == 60);
    CHECK(giii_clock_set_tz_posix(&s_clock, EU) == GIII_TZ_OK && s_changes == before + 1);
    giii_civil_t lc;
    giii_clock_local(&s_clock, utc(2026, 3, 29, 0, 59, 0), &lc);
    CHECK(lc.hour == 1 && lc.minute == 59);
    giii_clock_local(&s_clock, utc(2026, 3, 29, 1, 0, 0), &lc);
    CHECK(lc.hour == 3 && lc.minute == 0);
    giii_tz_t at;
    bool dst;
    giii_clock_tz_at(&s_clock, utc(2026, 7, 1, 0, 0, 0), &at, &dst);
    CHECK(dst && at.offset_min == 120 && strcmp(at.name, "CEST") == 0);

    /* nothing yet; the event arrives when the clock passes the switch */
    CHECK(!giii_clock_poll_zone(&s_clock));
    advance_s(30);
    CHECK(!giii_clock_poll_zone(&s_clock) && s_changes == before + 1);
    advance_s(40);
    CHECK(giii_clock_poll_zone(&s_clock) && s_changes == before + 2);
    CHECK(s_last_change.kind == GIII_TIME_CHANGE_ZONE && s_last_change.old_offset_s == 3600 &&
          s_last_change.new_offset_s == 7200);
    CHECK(!giii_clock_poll_zone(&s_clock)); /* reported once */
    /* and back in October */
    giii_clock_set(&s_clock, utc(2026, 10, 25, 0, 59, 0), 0, GIII_TIME_USER);
    CHECK(!giii_clock_poll_zone(&s_clock));
    advance_s(120);
    CHECK(giii_clock_poll_zone(&s_clock) && s_last_change.old_offset_s == 7200 &&
          s_last_change.new_offset_s == 3600);

    /* a wall clock that is not trusted has no zone event */
    giii_clock_invalidate(&s_clock);
    CHECK(!giii_clock_poll_zone(&s_clock));

    /* fixed offsets still behave exactly as before */
    CHECK(giii_clock_set_tz(&s_clock, 540, "JST") == GIII_OK);
    giii_clock_local(&s_clock, utc(2026, 7, 1, 15, 0, 0), &lc);
    CHECK(lc.day == 2 && lc.hour == 0 && strcmp(s_clock.tz.name, "JST") == 0 &&
          s_clock.tz.offset_min == 540);
    giii_clock_tz_at(&s_clock, 0, &at, &dst);
    CHECK(at.offset_min == 540 && !dst && strcmp(at.name, "JST") == 0);

    /* civil -> epoch with the documented gap / overlap rules */
    giii_clock_set_tz_posix(&s_clock, US);
    giii_civil_t c = {.year = 2026, .month = 3, .day = 8, .hour = 2, .minute = 30};
    int64_t e;
    giii_tz_fold_t fold;
    CHECK(giii_clock_local_to_epoch(&s_clock, &c, &e, &fold) == GIII_OK);
    CHECK(fold == GIII_TZ_GAP && e == utc(2026, 3, 8, 7, 0, 0));
    c = (giii_civil_t){.year = 2026, .month = 11, .day = 1, .hour = 1, .minute = 30};
    CHECK(giii_clock_local_to_epoch(&s_clock, &c, &e, NULL) == GIII_OK);
    CHECK(e == utc(2026, 11, 1, 5, 30, 0));
    c.month = 13;
    CHECK(giii_clock_local_to_epoch(&s_clock, &c, &e, NULL) == GIII_ERR_INVALID_ARG);
}

/* Runs a daily local job and collects when it was scheduled, ticking every 10 minutes. */
static int collect_runs(int64_t from, int64_t to, uint16_t id, int64_t *sched, int max)
{
    int n = 0;
    for (int64_t t = from; t <= to; t += 600) {
        giii_clock_set(&s_clock, t, 0, GIII_TIME_USER);
        s_nruns = 0;
        giii_jobs_tick(&s_js, 0);
        for (int i = 0; i < s_nruns && i < 64; i++) {
            CHECK(!s_runs[i].late);
            if (s_runs[i].job == id && n < max) {
                sched[n++] = s_runs[i].scheduled_epoch_s;
            }
        }
    }
    return n;
}

static giii_job_spec_t daily_local(int64_t first)
{
    giii_job_spec_t s = every(86400, GIII_LATE_RUN_ONCE);
    s.at_epoch_s = first;
    s.local = true;
    s.window_s = 3600;
    return s;
}

static void test_jobs_daily_local_across_switches(void)
{
    jobs_setup();
    giii_clock_set(&s_clock, utc(2026, 3, 5, 12, 0, 0), 0, GIII_TIME_USER);
    CHECK(giii_clock_set_tz_posix(&s_clock, US) == GIII_TZ_OK);
    /* spring: 02:30 daily, first on 2026-03-06 (EST) */
    uint16_t id;
    giii_job_spec_t s = daily_local(utc(2026, 3, 6, 7, 30, 0));
    CHECK(giii_jobs_add(&s_js, 1, "dev.t.pet", &s, &id, NULL, 0) == GIII_OK);
    int64_t got[8];
    int n = collect_runs(utc(2026, 3, 5, 12, 0, 0), utc(2026, 3, 10, 0, 0, 0), id, got, 8);
    CHECK(n == 4);
    CHECK(got[0] == utc(2026, 3, 6, 7, 30, 0));
    CHECK(got[1] == utc(2026, 3, 7, 7, 30, 0));
    CHECK(got[2] == utc(2026, 3, 8, 7, 0, 0));  /* 02:30 does not exist: 03:00 EDT */
    CHECK(got[3] == utc(2026, 3, 9, 6, 30, 0)); /* back to 02:30, now EDT */

    /* autumn: a 02:30 job and a 01:30 job (which happens twice on Nov 1) */
    jobs_setup();
    giii_clock_set(&s_clock, utc(2026, 10, 30, 12, 0, 0), 0, GIII_TIME_USER);
    giii_clock_set_tz_posix(&s_clock, US);
    uint16_t a, b;
    s = daily_local(utc(2026, 10, 31, 6, 30, 0)); /* 02:30 EDT */
    giii_jobs_add(&s_js, 1, "dev.t.pet", &s, &a, NULL, 0);
    s = daily_local(utc(2026, 10, 31, 5, 30, 0)); /* 01:30 EDT */
    giii_jobs_add(&s_js, 2, "dev.t.clock", &s, &b, NULL, 0);
    int64_t ga[8], gb[8];
    int na = 0, nb = 0;
    for (int64_t t = utc(2026, 10, 30, 12, 0, 0); t <= utc(2026, 11, 3, 0, 0, 0); t += 600) {
        giii_clock_set(&s_clock, t, 0, GIII_TIME_USER);
        s_nruns = 0;
        giii_jobs_tick(&s_js, 0);
        for (int i = 0; i < s_nruns; i++) {
            if (s_runs[i].job == a && na < 8) {
                ga[na++] = s_runs[i].scheduled_epoch_s;
            }
            if (s_runs[i].job == b && nb < 8) {
                gb[nb++] = s_runs[i].scheduled_epoch_s;
            }
        }
    }
    CHECK(na == 3 && ga[0] == utc(2026, 10, 31, 6, 30, 0) && ga[1] == utc(2026, 11, 1, 7, 30, 0) &&
          ga[2] == utc(2026, 11, 2, 7, 30, 0));
    /* once in the repeated hour: the first 01:30, not the second */
    CHECK(nb == 3 && gb[0] == utc(2026, 10, 31, 5, 30, 0) && gb[1] == utc(2026, 11, 1, 5, 30, 0) &&
          gb[2] == utc(2026, 11, 2, 6, 30, 0));

    /* a plain EVERY job counts seconds and drifts an hour against the wall clock */
    jobs_setup();
    giii_clock_set(&s_clock, utc(2026, 3, 5, 12, 0, 0), 0, GIII_TIME_USER);
    giii_clock_set_tz_posix(&s_clock, US);
    s = daily_local(utc(2026, 3, 6, 7, 30, 0));
    s.local = false;
    giii_jobs_add(&s_js, 1, "dev.t.pet", &s, &id, NULL, 0);
    n = collect_runs(utc(2026, 3, 5, 12, 0, 0), utc(2026, 3, 10, 0, 0, 0), id, got, 8);
    CHECK(n == 4 && got[2] == utc(2026, 3, 8, 7, 30, 0) && got[3] == utc(2026, 3, 9, 7, 30, 0));
}

static void test_jobs_local_catch_up_and_rules(void)
{
    jobs_setup();
    giii_clock_set(&s_clock, utc(2026, 3, 5, 12, 0, 0), 0, GIII_TIME_USER);
    giii_clock_set_tz_posix(&s_clock, US);
    uint16_t id;
    giii_job_spec_t s = daily_local(utc(2026, 3, 6, 7, 30, 0));
    s.late = GIII_LATE_CATCH_UP;
    s.max_catch_up = 3;
    giii_jobs_add(&s_js, 1, "dev.t.pet", &s, &id, NULL, 0);
    /* 200 days in a drawer, over both a spring and (later) an autumn switch: one bounded tick */
    giii_clock_set(&s_clock, utc(2026, 9, 24, 12, 0, 0), 0, GIII_TIME_USER);
    s_nruns = 0;
    CHECK(giii_jobs_tick(&s_js, 0) == 3);
    CHECK(s_runs[2].scheduled_epoch_s == utc(2026, 9, 24, 6, 30, 0)); /* 02:30 EDT */
    CHECK(s_runs[0].scheduled_epoch_s == utc(2026, 9, 22, 6, 30, 0));
    CHECK(s_runs[0].missed == 200 && s_runs[0].count == 3);
    giii_civil_t lc;
    const giii_job_t *j = giii_jobs_get(&s_js, id);
    giii_clock_local(&s_clock, j->next_epoch_s, &lc);
    CHECK(j->next_epoch_s > utc(2026, 9, 24, 12, 0, 0) && lc.hour == 2 && lc.minute == 30 &&
          lc.day == 25);
    /* after the autumn switch the same job keeps 02:30 local */
    giii_clock_set(&s_clock, utc(2026, 12, 1, 12, 0, 0), 0, GIII_TIME_USER);
    s_nruns = 0;
    giii_jobs_tick(&s_js, 0);
    j = giii_jobs_get(&s_js, id);
    giii_clock_local(&s_clock, j->next_epoch_s, &lc);
    CHECK(lc.hour == 2 && lc.minute == 30 && lc.day == 2 && lc.month == 12);

    /* changing the timezone moves the next run to the same local time under the new rule */
    giii_clock_set_tz_posix(&s_clock, "JST-9");
    giii_time_change_t ch = {.kind = GIII_TIME_CHANGE_ZONE,
                             .new_epoch_s = utc(2026, 12, 1, 12, 0, 0)};
    giii_jobs_time_changed(&s_js, &ch);
    j = giii_jobs_get(&s_js, id);
    CHECK(j->next_epoch_s == utc(2026, 12, 1, 17, 30, 0));

    /* validation */
    s = daily_local(utc(2026, 3, 6, 7, 30, 0));
    s.interval_s = 86400 + 3600;
    char why[96];
    CHECK(giii_jobs_add(&s_js, 3, "dev.t.x", &s, NULL, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    s = daily_local(utc(2026, 3, 6, 7, 30, 0));
    s.trigger = GIII_JOB_AT;
    CHECK(giii_jobs_add(&s_js, 3, "dev.t.x", &s, NULL, why, sizeof(why)) == GIII_ERR_INVALID_ARG);

    /* persistence keeps the local time of day */
    jobs_setup();
    giii_clock_set(&s_clock, utc(2026, 3, 7, 12, 0, 0), 0, GIII_TIME_USER);
    giii_clock_set_tz_posix(&s_clock, US);
    s = daily_local(utc(2026, 3, 8, 7, 0, 0)); /* 03:00 EDT */
    s.persistent = true;
    s.wake = true;
    giii_jobs_add(&s_js, 1, "dev.t.pet", &s, &id, NULL, 0);
    static uint8_t buf[512];
    size_t len = giii_jobs_save(&s_js, buf, sizeof(buf));
    CHECK(len > 0);
    giii_jobs_t restored;
    giii_jobs_init(&restored, &s_clock, run_job, NULL, 4);
    CHECK(giii_jobs_load(&restored, buf, len) == GIII_OK);
    const giii_job_t *r = giii_jobs_get(&restored, id);
    CHECK(r != NULL && r->spec.local && r->tod_s == 3 * 3600 &&
          r->next_day == utc(2026, 3, 8, 0, 0, 0) / 86400);
    CHECK(r->next_epoch_s == utc(2026, 3, 8, 7, 0, 0));
    buf[len - 5] ^= 0x01; /* the CRC covers the time of day too */
    CHECK(giii_jobs_load(&restored, buf, len) == GIII_ERR_CORRUPT);
}

static void test_wake_plan_across_a_switch(void)
{
    jobs_setup();
    giii_clock_set(&s_clock, utc(2026, 3, 7, 7, 0, 0), 0, GIII_TIME_USER);
    giii_clock_set_tz_posix(&s_clock, US);
    giii_job_spec_t s = daily_local(utc(2026, 3, 7, 7, 30, 0)); /* 02:30 EST */
    s.wake = true;
    giii_jobs_add(&s_js, 1, "dev.t.pet", &s, NULL, NULL, 0);
    giii_clock_set(&s_clock, utc(2026, 3, 7, 7, 31, 0), 0, GIII_TIME_USER);
    CHECK(giii_jobs_tick(&s_js, 0) == 1);
    giii_wake_plan_t p;
    giii_jobs_wake_plan(&s_js, NULL, &p);
    /* tomorrow's 02:30 is skipped: the device wakes at the end of the gap */
    CHECK(p.any && p.epoch_s == utc(2026, 3, 8, 7, 0, 0));
    /* the RTC alarm field is read in the zone in force at the wake, not at planning time */
    giii_tz_t tz;
    giii_clock_tz_at(&s_clock, p.epoch_s, &tz, NULL);
    giii_jobs_wake_plan(&s_js, &tz, &p);
    CHECK(p.rtc_hour == 3 && p.rtc_minute == 0 && p.rtc_epoch_s <= p.epoch_s);
}

int main(void)
{
    RUN(test_civil);
    RUN(test_clock_sources_and_events);
    RUN(test_elapsed_for_pets);
    RUN(test_jobs_missed_runs_are_bounded);
    RUN(test_jobs_clock_changes);
    RUN(test_jobs_triggers_conditions_and_limits);
    RUN(test_jobs_owner_control_and_lifecycle);
    RUN(test_wake_plan);
    RUN(test_jobs_persistence);
    RUN(test_tz_parse);
    RUN(test_tz_offsets_around_switches);
    RUN(test_tz_local_to_utc);
    RUN(test_clock_posix_tz_and_zone_events);
    RUN(test_jobs_daily_local_across_switches);
    RUN(test_jobs_local_catch_up_and_rules);
    RUN(test_wake_plan_across_a_switch);
    RUN(test_power_idle_and_locks);
    RUN(test_power_battery);
    RUN(test_rtc_glue);
    TEST_EXIT();
}
