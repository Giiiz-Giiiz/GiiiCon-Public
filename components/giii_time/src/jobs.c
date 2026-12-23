#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/time/jobs.h"

#define MAX_OVERRUNS 3
#define MAX_FAILURES 5
#define SAVE_MAGIC_V1 "GJB1" /* before local-time jobs; still loaded */
#define SAVE_MAGIC_V2 "GJB2"

static giii_err_t say(char *why, size_t len, giii_err_t err, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return err;
}

void giii_jobs_init(giii_jobs_t *js, giii_clock_t *clock,
                    giii_err_t (*run)(void *ctx, const giii_job_t *job, const giii_job_run_t *info),
                    void *ctx, uint8_t max_per_app)
{
    memset(js, 0, sizeof(*js));
    js->clock = clock;
    js->run = run;
    js->ctx = ctx;
    js->max_per_app = max_per_app != 0 ? max_per_app : 4;
    js->next_id = 1;
}

bool giii_jobs_blocked(const giii_jobs_t *js, const char *app)
{
    for (int i = 0; i < GIII_JOBS_BLOCKED; i++) {
        if (js->blocked[i][0] != '\0' && strcmp(js->blocked[i], app) == 0) {
            return true;
        }
    }
    return false;
}

giii_err_t giii_jobs_block(giii_jobs_t *js, const char *app, bool blocked)
{
    if (app == NULL || app[0] == '\0' || strlen(app) >= sizeof(js->blocked[0])) {
        return GIII_ERR_INVALID_ARG;
    }
    for (int i = 0; i < GIII_JOBS_BLOCKED; i++) {
        if (strcmp(js->blocked[i], app) == 0) {
            if (!blocked) {
                js->blocked[i][0] = '\0';
            }
            return GIII_OK;
        }
    }
    if (!blocked) {
        return GIII_OK;
    }
    for (int i = 0; i < GIII_JOBS_BLOCKED; i++) {
        if (js->blocked[i][0] == '\0') {
            (void)snprintf(js->blocked[i], sizeof(js->blocked[i]), "%s", app);
            return GIII_OK;
        }
    }
    return GIII_ERR_NO_SPACE;
}

static bool wall_trusted(const giii_jobs_t *js, int64_t *now_s)
{
    giii_wall_t w = giii_clock_wall(js->clock);
    *now_s = w.epoch_s;
    return w.source != GIII_TIME_UNKNOWN;
}

static int64_t floor_div(int64_t a, int64_t b)
{
    int64_t q = a / b;
    return a % b < 0 ? q - 1 : q;
}

/* UTC instant of the job's local time of day on local date `day` (days since 1970). */
static int64_t local_at(const giii_jobs_t *js, const giii_job_t *j, int64_t day)
{
    int64_t utc;
    (void)giii_tz_local_to_utc(&js->clock->rule, day * 86400 + j->tod_s, &utc);
    return utc;
}

/* The local date and time of day that `epoch_s` has in the current timezone. */
static void local_anchor(const giii_jobs_t *js, giii_job_t *j, int64_t epoch_s)
{
    int64_t wall = epoch_s + giii_tz_offset_at(&js->clock->rule, epoch_s, NULL);
    j->next_day = floor_div(wall, 86400);
    j->tod_s = (int32_t)(wall - j->next_day * 86400);
}

/* The m-th run after the one at next_epoch_s (m = 0 is that run). */
static int64_t occurrence(const giii_jobs_t *js, const giii_job_t *j, int64_t m)
{
    if (!j->spec.local) {
        return j->next_epoch_s + m * j->spec.interval_s;
    }
    return m == 0 ? j->next_epoch_s
                  : local_at(js, j, j->next_day + m * (j->spec.interval_s / 86400));
}

static giii_err_t check_spec(const giii_job_spec_t *s, char *why, size_t len)
{
    if (s->name[0] == '\0' || memchr(s->name, '\0', sizeof(s->name)) == NULL) {
        return say(why, len, GIII_ERR_INVALID_ARG, "job needs a name of at most 23 bytes");
    }
    if (s->late < GIII_LATE_RUN_ONCE || s->late > GIII_LATE_CATCH_UP) {
        return say(why, len, GIII_ERR_INVALID_ARG, "unknown late policy");
    }
    if (s->late == GIII_LATE_CATCH_UP && (s->max_catch_up < 1 || s->max_catch_up > 16)) {
        return say(why, len, GIII_ERR_INVALID_ARG, "max_catch_up must be 1..16");
    }
    if (s->conditions &
        (uint8_t) ~(GIII_JOB_NEEDS_CHARGING | GIII_JOB_NEEDS_NETWORK | GIII_JOB_NEEDS_IDLE)) {
        return say(why, len, GIII_ERR_INVALID_ARG, "unknown conditions");
    }
    if (s->budget_ms > 10000) {
        return say(why, len, GIII_ERR_INVALID_ARG, "budget above 10 s: split the work");
    }
    if (s->local && s->trigger != GIII_JOB_EVERY) {
        return say(why, len, GIII_ERR_INVALID_ARG, "only EVERY can be anchored to local time");
    }
    switch (s->trigger) {
    case GIII_JOB_AT:
        if (s->at_epoch_s <= 0) {
            return say(why, len, GIII_ERR_INVALID_ARG, "AT needs a wall time");
        }
        break;
    case GIII_JOB_AFTER:
        if (s->delay_ms <= 0 || s->delay_ms > 30LL * 86400 * 1000) {
            return say(why, len, GIII_ERR_INVALID_ARG, "AFTER delay must be 1 ms..30 days");
        }
        break;
    case GIII_JOB_EVERY:
        if (s->interval_s < 60 || s->interval_s > 366LL * 86400) {
            return say(why, len, GIII_ERR_INVALID_ARG,
                       "EVERY interval must be 1 min..1 year (use events, not polling)");
        }
        if (s->window_s > s->interval_s) {
            return say(why, len, GIII_ERR_INVALID_ARG, "window longer than the interval");
        }
        if (s->local && s->interval_s % 86400 != 0) {
            return say(why, len, GIII_ERR_INVALID_ARG, "a local-time job repeats in whole days");
        }
        break;
    case GIII_JOB_ON_EVENT:
        if (s->event < GIII_JOBEV_CHARGER_ON || s->event > GIII_JOBEV_BOOT) {
            return say(why, len, GIII_ERR_INVALID_ARG, "unknown event");
        }
        break;
    default:
        return say(why, len, GIII_ERR_INVALID_ARG, "unknown trigger");
    }
    return GIII_OK;
}

giii_err_t giii_jobs_add(giii_jobs_t *js, giii_owner_t owner, const char *app,
                         const giii_job_spec_t *spec, uint16_t *out_id, char *why, size_t why_len)
{
    if (app == NULL || app[0] == '\0' || strlen(app) >= sizeof(js->jobs[0].app) || spec == NULL) {
        return say(why, why_len, GIII_ERR_INVALID_ARG, "job needs an app id");
    }
    giii_err_t err = check_spec(spec, why, why_len);
    if (err != GIII_OK) {
        return err;
    }
    if (giii_jobs_blocked(js, app)) {
        return say(why, why_len, GIII_ERR_DENIED,
                   "background execution of this app was stopped by the owner");
    }
    int count = 0;
    int slot = -1;
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        if (js->jobs[i].used && strcmp(js->jobs[i].app, app) == 0) {
            count++;
        } else if (!js->jobs[i].used && slot < 0) {
            slot = i;
        }
    }
    if (count >= js->max_per_app) {
        return say(why, why_len, GIII_ERR_QUOTA, "at most %u jobs per app", js->max_per_app);
    }
    if (slot < 0) {
        return say(why, why_len, GIII_ERR_NO_SPACE, "job table full");
    }
    giii_job_t *j = &js->jobs[slot];
    memset(j, 0, sizeof(*j));
    j->used = true;
    j->id = js->next_id++;
    if (js->next_id == 0) {
        js->next_id = 1;
    }
    j->owner = owner;
    (void)snprintf(j->app, sizeof(j->app), "%s", app);
    j->spec = *spec;
    if (j->spec.budget_ms == 0) {
        j->spec.budget_ms = 1000;
    }
    int64_t now_s;
    bool trusted = wall_trusted(js, &now_s);
    switch (spec->trigger) {
    case GIII_JOB_AT:
        j->next_epoch_s = spec->at_epoch_s;
        break;
    case GIII_JOB_EVERY:
        if (spec->local) {
            /* the local time of day of the first run is kept for every later run */
            local_anchor(js, j, spec->at_epoch_s > 0 ? spec->at_epoch_s : now_s);
            if (spec->at_epoch_s > 0) {
                j->next_epoch_s = spec->at_epoch_s;
            } else {
                j->next_day += spec->interval_s / 86400;
                j->next_epoch_s = local_at(js, j, j->next_day);
            }
        } else {
            j->next_epoch_s = spec->at_epoch_s > 0 ? spec->at_epoch_s : now_s + spec->interval_s;
        }
        break;
    case GIII_JOB_AFTER:
        j->due_mono_us = giii_clock_mono_us(js->clock) + spec->delay_ms * 1000;
        j->next_epoch_s = trusted ? now_s + (spec->delay_ms + 999) / 1000 : 0;
        break;
    default:
        break;
    }
    if (out_id != NULL) {
        *out_id = j->id;
    }
    return GIII_OK;
}

static giii_job_t *find(giii_jobs_t *js, uint16_t id)
{
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        if (js->jobs[i].used && js->jobs[i].id == id) {
            return &js->jobs[i];
        }
    }
    return NULL;
}

const giii_job_t *giii_jobs_get(const giii_jobs_t *js, uint16_t id)
{
    return find((giii_jobs_t *)js, id);
}

giii_err_t giii_jobs_cancel(giii_jobs_t *js, const char *app, uint16_t id)
{
    giii_job_t *j = find(js, id);
    if (j == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (app == NULL || strcmp(j->app, app) != 0) {
        return GIII_ERR_DENIED;
    }
    memset(j, 0, sizeof(*j));
    return GIII_OK;
}

void giii_jobs_owner_exit(giii_jobs_t *js, giii_owner_t owner)
{
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        giii_job_t *j = &js->jobs[i];
        if (j->used && j->owner == owner) {
            if (j->spec.persistent) {
                j->owner = GIII_OWNER_NONE;
            } else {
                memset(j, 0, sizeof(*j));
            }
        }
    }
}

void giii_jobs_owner_start(giii_jobs_t *js, giii_owner_t owner, const char *app)
{
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        giii_job_t *j = &js->jobs[i];
        if (j->used && strcmp(j->app, app) == 0) {
            j->owner = owner;
        }
    }
}

static void invoke(giii_jobs_t *js, giii_job_t *j, giii_job_run_t *info)
{
    int64_t t0 = giii_clock_mono_us(js->clock);
    giii_err_t r = js->run != NULL ? js->run(js->ctx, j, info) : GIII_OK;
    int64_t dt = giii_clock_mono_us(js->clock) - t0;
    j->last_duration_us = dt;
    j->last_run_epoch_s = info->now_epoch_s;
    j->runs++;
    if (info->late) {
        j->late_runs++;
    }
    if (dt > (int64_t)j->spec.budget_ms * 1000) {
        if (++j->overruns >= MAX_OVERRUNS) {
            j->disabled =
                true; /* repeatedly over budget: stop it, keep it visible in diagnostics */
        }
    }
    if (r != GIII_OK) {
        j->failures++;
        if (++j->consecutive_failures >= MAX_FAILURES) {
            j->disabled = true;
        }
    } else {
        j->consecutive_failures = 0;
    }
}

static bool runnable(const giii_jobs_t *js, const giii_job_t *j, uint8_t conditions)
{
    return j->used && !j->disabled && !giii_jobs_blocked(js, j->app) &&
           (j->spec.conditions & (uint8_t)~conditions) == 0;
}

static uint32_t run_every(giii_jobs_t *js, giii_job_t *j, int64_t now_s, uint8_t source)
{
    if (now_s < j->next_epoch_s) {
        return 0;
    }
    int64_t iv = j->spec.interval_s;
    int64_t k = (now_s - j->next_epoch_s) / iv; /* runs missed before the latest one */
    if (j->spec.local) {
        /* a switch makes a day 23 or 25 h long: the estimate can be one run off */
        for (int i = 0; i < 3 && occurrence(js, j, k + 1) <= now_s; i++) {
            k++;
        }
        for (int i = 0; i < 3 && k > 0 && occurrence(js, j, k) > now_s; i++) {
            k--;
        }
    }
    int64_t latest = occurrence(js, j, k);
    giii_job_run_t info = {.job = j->id, .now_epoch_s = now_s, .count = 1, .time_source = source};
    uint32_t runs = 0;
    uint16_t id = j->id;
    switch (j->spec.late) {
    case GIII_LATE_SKIP:
        info.scheduled_epoch_s = latest;
        info.missed = (uint32_t)(k > UINT32_MAX ? UINT32_MAX : k);
        j->skipped += info.missed;
        if (now_s - latest <= (int64_t)j->spec.window_s) {
            invoke(js, j, &info);
            runs = 1;
        } else {
            j->skipped++;
        }
        break;
    case GIII_LATE_CATCH_UP: {
        int64_t total = k + 1;
        int64_t n = total < j->spec.max_catch_up ? total : j->spec.max_catch_up;
        info.missed = (uint32_t)(total - n > UINT32_MAX ? UINT32_MAX : total - n);
        info.count = (uint16_t)n;
        j->skipped += info.missed;
        for (int64_t i = 0; i < n && find(js, id) == j && !j->disabled; i++) {
            info.index = (uint16_t)i;
            info.scheduled_epoch_s = occurrence(js, j, k - (n - 1 - i));
            info.late = now_s - info.scheduled_epoch_s > (int64_t)j->spec.window_s;
            invoke(js, j, &info);
            runs++;
        }
        break;
    }
    default: /* RUN_ONCE */
        info.scheduled_epoch_s = j->next_epoch_s;
        info.missed = (uint32_t)(k > UINT32_MAX ? UINT32_MAX : k);
        info.late = now_s - j->next_epoch_s > (int64_t)j->spec.window_s;
        invoke(js, j, &info);
        runs = 1;
        break;
    }
    if (find(js, id) == j) {
        j->missed_total += (uint32_t)(k > UINT32_MAX ? UINT32_MAX : k);
        int64_t next = occurrence(js, j, k + 1);
        if (j->spec.local) {
            j->next_day += (k + 1) * (iv / 86400);
        }
        j->next_epoch_s = next;
    }
    return runs;
}

uint32_t giii_jobs_tick(giii_jobs_t *js, uint8_t conditions)
{
    (void)giii_clock_poll_zone(js->clock); /* a DST switch is reported before jobs are judged */
    int64_t now_s;
    bool trusted = wall_trusted(js, &now_s);
    uint8_t source = giii_clock_wall(js->clock).source;
    int64_t mono = giii_clock_mono_us(js->clock);
    uint32_t runs = 0;
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        giii_job_t *j = &js->jobs[i];
        if (!runnable(js, j, conditions)) {
            continue;
        }
        giii_job_run_t info = {
            .job = j->id, .now_epoch_s = now_s, .count = 1, .time_source = source};
        switch (j->spec.trigger) {
        case GIII_JOB_AT:
            if (!trusted) {
                js->deferred_untrusted++; /* never fire a wall-time job on a clock we do not trust
                                           */
                break;
            }
            if (now_s >= j->next_epoch_s) {
                info.scheduled_epoch_s = j->next_epoch_s;
                info.late = now_s - j->next_epoch_s > (int64_t)j->spec.window_s;
                if (info.late && j->spec.late == GIII_LATE_SKIP) {
                    j->skipped++;
                } else {
                    invoke(js, j, &info);
                    runs++;
                }
                memset(j, 0, sizeof(*j)); /* one-shot */
            }
            break;
        case GIII_JOB_AFTER: {
            bool due = j->due_mono_us != 0
                           ? mono >= j->due_mono_us
                           : (trusted && j->next_epoch_s != 0 && now_s >= j->next_epoch_s);
            if (due) {
                info.scheduled_epoch_s = j->next_epoch_s;
                invoke(js, j, &info);
                runs++;
                memset(j, 0, sizeof(*j));
            }
            break;
        }
        case GIII_JOB_EVERY:
            if (!trusted) {
                js->deferred_untrusted++;
                break;
            }
            runs += run_every(js, j, now_s, source);
            break;
        default:
            break;
        }
    }
    return runs;
}

uint32_t giii_jobs_event(giii_jobs_t *js, uint8_t event, uint8_t conditions)
{
    int64_t now_s;
    (void)wall_trusted(js, &now_s);
    uint32_t runs = 0;
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        giii_job_t *j = &js->jobs[i];
        if (runnable(js, j, conditions) && j->spec.trigger == GIII_JOB_ON_EVENT &&
            j->spec.event == event) {
            giii_job_run_t info = {.job = j->id,
                                   .now_epoch_s = now_s,
                                   .count = 1,
                                   .time_source = giii_clock_wall(js->clock).source};
            invoke(js, j, &info);
            runs++;
        }
    }
    return runs;
}

void giii_jobs_time_changed(giii_jobs_t *js, const giii_time_change_t *ch)
{
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        giii_job_t *j = &js->jobs[i];
        if (!j->used || j->spec.trigger != GIII_JOB_EVERY) {
            continue;
        }
        if (ch->kind == GIII_TIME_CHANGE_ZONE) {
            if (j->spec.local) {
                /* same local date and time of day, now under the new rule */
                j->next_epoch_s = local_at(js, j, j->next_day);
            }
        } else if (j->next_epoch_s - ch->new_epoch_s > j->spec.interval_s) {
            /* the clock went back: do not wait the jump out, keep the rhythm from now */
            j->next_epoch_s = ch->new_epoch_s + j->spec.interval_s;
            if (j->spec.local) {
                int32_t tod = j->tod_s;
                local_anchor(js, j, j->next_epoch_s);
                j->tod_s = tod;
                j->next_epoch_s = local_at(js, j, j->next_day);
            }
        }
    }
}

/* --- wake plan ----------------------------------------------------------------------- */

void giii_jobs_wake_plan(const giii_jobs_t *js, const giii_tz_t *rtc_tz, giii_wake_plan_t *out)
{
    memset(out, 0, sizeof(*out));
    int64_t now_s;
    bool trusted = wall_trusted(js, &now_s);
    int64_t mono = giii_clock_mono_us(js->clock);
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        const giii_job_t *j = &js->jobs[i];
        if (!j->used || j->disabled || !j->spec.wake || giii_jobs_blocked(js, j->app)) {
            continue;
        }
        int64_t t;
        if (j->spec.trigger == GIII_JOB_AFTER && j->due_mono_us != 0) {
            if (!trusted) {
                continue;
            }
            t = now_s + (j->due_mono_us - mono + 999999) / 1000000;
        } else if (j->spec.trigger == GIII_JOB_AT || j->spec.trigger == GIII_JOB_EVERY ||
                   j->spec.trigger == GIII_JOB_AFTER) {
            if (!trusted || j->next_epoch_s == 0) {
                continue; /* a wake on an untrusted clock would be a guess */
            }
            t = j->next_epoch_s;
        } else {
            continue;
        }
        if (!out->any || t < out->epoch_s) {
            out->any = true;
            out->epoch_s = t;
            out->job = j->id;
            (void)snprintf(out->app, sizeof(out->app), "%s", j->app);
        }
    }
    if (!out->any) {
        return;
    }
    out->rtc_epoch_s = out->epoch_s - (out->epoch_s % 60 + 60) % 60; /* round down to the minute */
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        const giii_job_t *j = &js->jobs[i];
        if (j->used && !j->disabled && j->spec.wake && j->next_epoch_s >= out->rtc_epoch_s &&
            j->next_epoch_s < out->rtc_epoch_s + 60) {
            out->count++;
        }
    }
    if (out->count == 0) {
        out->count = 1;
    }
    giii_civil_t c;
    giii_epoch_to_civil(out->rtc_epoch_s + (rtc_tz != NULL ? rtc_tz->offset_min * 60 : 0), &c);
    out->rtc_hour = c.hour;
    out->rtc_minute = c.minute;
}

/* --- persistence ------------------------------------------------------------------------ */

static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t) - (int32_t)(c & 1u));
        }
    }
    return ~c;
}

static void put(uint8_t **p, uint64_t v, int bytes)
{
    for (int i = 0; i < bytes; i++) {
        *(*p)++ = (uint8_t)(v >> (8 * i));
    }
}

static uint64_t get(const uint8_t **p, int bytes)
{
    uint64_t v = 0;
    for (int i = 0; i < bytes; i++) {
        v |= (uint64_t) * (*p)++ << (8 * i);
    }
    return v;
}

#define ENTRY_BYTES_V1 (48 + 24 + 6 + 8 + 8 + 8 + 4 + 4 + 1 + 8 + 2)
#define ENTRY_BYTES (ENTRY_BYTES_V1 + 1 + 4) /* + local, tod_s */

size_t giii_jobs_save(const giii_jobs_t *js, uint8_t *buf, size_t cap)
{
    uint16_t n = 0;
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        n = (uint16_t)(n + (js->jobs[i].used && js->jobs[i].spec.persistent ? 1 : 0));
    }
    size_t need = 4 + 2 + (size_t)n * ENTRY_BYTES + 4;
    if (cap < need) {
        return 0;
    }
    uint8_t *p = buf;
    for (int i = 0; i < 4; i++) {
        *p++ = (uint8_t)SAVE_MAGIC_V2[i]; /* 4 bytes, no terminator */
    }
    put(&p, n, 2);
    int64_t now_s;
    bool trusted = wall_trusted(js, &now_s);
    int64_t mono = giii_clock_mono_us(js->clock);
    for (int i = 0; i < GIII_JOBS_MAX; i++) {
        const giii_job_t *j = &js->jobs[i];
        if (!j->used || !j->spec.persistent) {
            continue;
        }
        memcpy(p, j->app, 48);
        p += 48;
        memcpy(p, j->spec.name, 24);
        p += 24;
        put(&p, j->spec.trigger, 1);
        put(&p, j->spec.late, 1);
        put(&p, j->spec.conditions, 1);
        put(&p, j->spec.max_catch_up, 1);
        put(&p, j->spec.persistent, 1);
        put(&p, j->spec.wake, 1);
        put(&p, (uint64_t)j->spec.at_epoch_s, 8);
        put(&p, (uint64_t)j->spec.delay_ms, 8);
        put(&p, (uint64_t)j->spec.interval_s, 8);
        put(&p, j->spec.window_s, 4);
        put(&p, j->spec.budget_ms, 4);
        put(&p, j->spec.event, 1);
        int64_t next = j->next_epoch_s;
        if (j->spec.trigger == GIII_JOB_AFTER && j->due_mono_us != 0 && trusted) {
            next = now_s +
                   (j->due_mono_us - mono + 999999) / 1000000; /* this boot's timer as wall time */
        }
        put(&p, (uint64_t)next, 8);
        put(&p, j->id, 2);
        put(&p, j->spec.local, 1);
        put(&p, (uint32_t)j->tod_s, 4);
    }
    put(&p, crc32(buf, (size_t)(p - buf)), 4);
    return (size_t)(p - buf);
}

giii_err_t giii_jobs_load(giii_jobs_t *js, const uint8_t *buf, size_t len)
{
    if (len < 10) {
        return GIII_ERR_CORRUPT;
    }
    bool v2 = memcmp(buf, SAVE_MAGIC_V2, 4) == 0;
    if (!v2 && memcmp(buf, SAVE_MAGIC_V1, 4) != 0) {
        return GIII_ERR_CORRUPT;
    }
    const uint8_t *p = buf + 4;
    uint16_t n = (uint16_t)get(&p, 2);
    if (len != 4 + 2 + (size_t)n * (v2 ? ENTRY_BYTES : ENTRY_BYTES_V1) + 4 || n > GIII_JOBS_MAX) {
        return GIII_ERR_CORRUPT;
    }
    const uint8_t *q = buf + len - 4;
    if (get(&q, 4) != crc32(buf, len - 4)) {
        return GIII_ERR_CORRUPT;
    }
    for (uint16_t e = 0; e < n; e++) {
        giii_job_t j;
        memset(&j, 0, sizeof(j));
        memcpy(j.app, p, 48);
        p += 48;
        memcpy(j.spec.name, p, 24);
        p += 24;
        j.spec.trigger = (uint8_t)get(&p, 1);
        j.spec.late = (uint8_t)get(&p, 1);
        j.spec.conditions = (uint8_t)get(&p, 1);
        j.spec.max_catch_up = (uint8_t)get(&p, 1);
        j.spec.persistent = get(&p, 1) != 0;
        j.spec.wake = get(&p, 1) != 0;
        j.spec.at_epoch_s = (int64_t)get(&p, 8);
        j.spec.delay_ms = (int64_t)get(&p, 8);
        j.spec.interval_s = (int64_t)get(&p, 8);
        j.spec.window_s = (uint32_t)get(&p, 4);
        j.spec.budget_ms = (uint32_t)get(&p, 4);
        j.spec.event = (uint8_t)get(&p, 1);
        j.next_epoch_s = (int64_t)get(&p, 8);
        j.id = (uint16_t)get(&p, 2);
        if (v2) {
            j.spec.local = get(&p, 1) != 0;
            j.tod_s = (int32_t)get(&p, 4);
        }
        j.app[sizeof(j.app) - 1] = '\0';
        j.spec.name[sizeof(j.spec.name) - 1] = '\0';
        if (j.app[0] == '\0' || check_spec(&j.spec, NULL, 0) != GIII_OK) {
            return GIII_ERR_CORRUPT; /* a valid CRC over invalid content is still refused */
        }
        if (j.spec.local) {
            if (j.tod_s < 0 || j.tod_s >= 86400) {
                return GIII_ERR_CORRUPT;
            }
            int64_t wall =
                j.next_epoch_s + giii_tz_offset_at(&js->clock->rule, j.next_epoch_s, NULL);
            j.next_day = floor_div(wall, 86400);
        }
        int slot = -1;
        for (int i = 0; i < GIII_JOBS_MAX; i++) {
            if (!js->jobs[i].used) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            return GIII_ERR_NO_SPACE;
        }
        j.used = true;
        j.owner = GIII_OWNER_NONE;
        if (find(js, j.id) != NULL) {
            j.id = js->next_id++;
        }
        if (j.id >= js->next_id) {
            js->next_id = (uint16_t)(j.id + 1);
        }
        js->jobs[slot] = j;
    }
    return GIII_OK;
}
