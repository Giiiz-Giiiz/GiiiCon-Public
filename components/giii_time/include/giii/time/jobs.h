/*
 * Background jobs (#18): event-driven work with an owner, a trigger, a
 * deadline window, a run budget, persistence and an explicit policy for runs
 * that were missed (device asleep, off, clock moved). The standard is "the
 * OS wakes you", never a busy loop. Catch-up is computed, not replayed, so a
 * device left in a drawer for a year does not run a year of ticks.
 *
 * Local-time jobs (`local`): a daily (or every N days) job keeps its time of
 * day in the user's timezone across daylight saving switches. A run whose
 * local time is skipped by a switch (02:30 on the spring-forward night) happens
 * at the end of the gap (03:00); a local time that happens twice (01:30 on the
 * fall-back night) runs once, at its first occurrence. Plain EVERY jobs count
 * seconds and ignore the timezone.
 */
#pragma once

#include "giii/time/clock.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_JOB_AT = 1,    /* once, at a wall time */
    GIII_JOB_AFTER = 2, /* once, after a delay (monotonic; converted to wall time if persisted) */
    GIII_JOB_EVERY = 3, /* periodic, anchored to wall time */
    GIII_JOB_ON_EVENT = 4, /* when an OS event happens (charger plugged, network up, ...) */
} giii_job_trigger_t;

typedef enum {
    GIII_LATE_RUN_ONCE =
        1,              /* missed runs collapse into one run that is told how many were missed */
    GIII_LATE_SKIP = 2, /* runs outside their window are dropped */
    GIII_LATE_CATCH_UP = 3, /* each missed run is delivered, up to max_catch_up */
} giii_job_late_t;

#define GIII_JOB_NEEDS_CHARGING 0x01
#define GIII_JOB_NEEDS_NETWORK 0x02
#define GIII_JOB_NEEDS_IDLE 0x04 /* screen off / no foreground activity */

typedef enum {
    GIII_JOBEV_CHARGER_ON = 1,
    GIII_JOBEV_CHARGER_OFF = 2,
    GIII_JOBEV_NETWORK_UP = 3,
    GIII_JOBEV_TIME_SET = 4,
    GIII_JOBEV_BOOT = 5,
} giii_job_event_t;

typedef struct {
    char name[24];
    uint8_t trigger; /* giii_job_trigger_t */
    uint8_t late;    /* giii_job_late_t */
    uint8_t conditions;
    uint8_t max_catch_up; /* CATCH_UP: 1..16 */
    bool persistent;      /* survives reboot and app exit (the OS relaunches the app to run it) */
    bool wake;            /* may wake the device from sleep */
    int64_t at_epoch_s;   /* AT, and the first run of EVERY (0 = now + interval) */
    int64_t delay_ms;     /* AFTER */
    int64_t interval_s;   /* EVERY: >= 60 */
    bool local;           /* EVERY: whole days (interval_s % 86400 == 0), at the local time of day
                             of at_epoch_s (0 = now) in the timezone at the time of adding */
    uint32_t window_s;    /* how late a run may still be "on time" */
    uint32_t budget_ms;   /* run time per invocation */
    uint8_t event;        /* ON_EVENT */
} giii_job_spec_t;

typedef struct {
    uint16_t job;
    int64_t scheduled_epoch_s; /* when it should have run (0 for events / AFTER) */
    int64_t now_epoch_s;
    uint32_t missed;       /* runs that did not happen before this one */
    uint16_t index, count; /* CATCH_UP: this is run index of count */
    bool late;             /* outside its window */
    uint8_t time_source;   /* wall clock confidence at the time of the run */
} giii_job_run_t;

typedef struct {
    bool used;
    bool disabled; /* by the scheduler after repeated failures / overruns */
    uint16_t id;
    giii_owner_t owner; /* GIII_OWNER_NONE while the app is not running */
    char app[48];
    giii_job_spec_t spec;
    int64_t next_epoch_s; /* AT / EVERY / persisted AFTER */
    int64_t next_day;     /* local EVERY: local date (days since 1970) next_epoch_s belongs to */
    int32_t tod_s;        /* local EVERY: seconds after local midnight */
    int64_t due_mono_us;  /* AFTER within this boot */
    uint32_t runs, late_runs, skipped, failures, overruns, missed_total;
    uint8_t consecutive_failures;
    int64_t last_run_epoch_s;
    int64_t last_duration_us;
} giii_job_t;

#define GIII_JOBS_MAX 24
#define GIII_JOBS_BLOCKED 8

typedef struct giii_jobs {
    giii_clock_t *clock;
    /* Runs one invocation. GIII_OK = done; anything else counts as a failure. */
    giii_err_t (*run)(void *ctx, const giii_job_t *job, const giii_job_run_t *info);
    void *ctx;
    uint8_t max_per_app;
    giii_job_t jobs[GIII_JOBS_MAX];
    uint16_t next_id;
    char blocked[GIII_JOBS_BLOCKED][48]; /* apps the owner stopped from running in background */
    uint32_t deferred_untrusted;         /* wall-time jobs held while the clock is unknown */
} giii_jobs_t;

void giii_jobs_init(giii_jobs_t *js, giii_clock_t *clock,
                    giii_err_t (*run)(void *ctx, const giii_job_t *job, const giii_job_run_t *info),
                    void *ctx, uint8_t max_per_app);
giii_err_t giii_jobs_add(giii_jobs_t *js, giii_owner_t owner, const char *app,
                         const giii_job_spec_t *spec, uint16_t *out_id, char *why, size_t why_len);
giii_err_t giii_jobs_cancel(giii_jobs_t *js, const char *app, uint16_t id);
/* App exited: its non-persistent jobs go away, persistent ones wait for a relaunch. */
void giii_jobs_owner_exit(giii_jobs_t *js, giii_owner_t owner);
/* App (re)launched: persistent jobs get their owner back. */
void giii_jobs_owner_start(giii_jobs_t *js, giii_owner_t owner, const char *app);
/* Owner control: stop / allow background execution for an app. */
giii_err_t giii_jobs_block(giii_jobs_t *js, const char *app, bool blocked);
bool giii_jobs_blocked(const giii_jobs_t *js, const char *app);
const giii_job_t *giii_jobs_get(const giii_jobs_t *js, uint16_t id);

/* Runs what is due. conditions: GIII_JOB_NEEDS_* that hold right now. Returns runs made. */
uint32_t giii_jobs_tick(giii_jobs_t *js, uint8_t conditions);
uint32_t giii_jobs_event(giii_jobs_t *js, uint8_t event, uint8_t conditions);
/*
 * The clock jumped or the timezone changed (listener). A jump back re-anchors
 * periodic jobs that the jump pushed far away; a ZONE change recomputes the
 * next run of local-time jobs.
 */
void giii_jobs_time_changed(giii_jobs_t *js, const giii_time_change_t *ch);

/* --- one wake schedule for everyone ----------------------------------------------- */

typedef struct {
    bool any;
    int64_t epoch_s; /* earliest wake-enabled due time */
    uint16_t job;    /* which job asked for it */
    char app[48];
    uint32_t count; /* jobs due within the same minute (served by one wake) */
    /* RTC alarms have minute resolution: wake at or before the earliest job, never after */
    uint8_t rtc_hour, rtc_minute;
    int64_t rtc_epoch_s; /* the minute the RTC alarm fires */
} giii_wake_plan_t;

void giii_jobs_wake_plan(const giii_jobs_t *js, const giii_tz_t *rtc_tz, giii_wake_plan_t *out);

/* --- persistence -------------------------------------------------------------------- */

/* Persistent jobs only. Returns bytes written, or 0 if cap is too small. */
size_t giii_jobs_save(const giii_jobs_t *js, uint8_t *buf, size_t cap);
/* Restores persistent jobs (owners unknown until the apps start). Rejects corrupt data. */
giii_err_t giii_jobs_load(giii_jobs_t *js, const uint8_t *buf, size_t len);

#ifdef __cplusplus
}
#endif
