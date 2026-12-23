#include <stdio.h>
#include <string.h>

#include "giii/time/clock.h"

#define CHECKPOINT_MAGIC 0x50434B47u /* "GKCP" */

/* Howard Hinnant's days_from_civil / civil_from_days. */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? (unsigned)-3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static bool leap(int32_t y)
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

bool giii_civil_valid(const giii_civil_t *c)
{
    static const uint8_t k_mdays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (c->year < 1970 || c->year > 9999 || c->month < 1 || c->month > 12 || c->day < 1 ||
        c->hour > 23 || c->minute > 59 || c->second > 59) {
        return false;
    }
    uint8_t md = (uint8_t)(k_mdays[c->month - 1] + (c->month == 2 && leap(c->year) ? 1 : 0));
    return c->day <= md;
}

int64_t giii_civil_to_epoch(const giii_civil_t *c)
{
    return days_from_civil(c->year, c->month, c->day) * 86400 + (int64_t)c->hour * 3600 +
           (int64_t)c->minute * 60 + c->second;
}

void giii_epoch_to_civil(int64_t epoch_s, giii_civil_t *out)
{
    int64_t days = epoch_s >= 0 ? epoch_s / 86400 : -((-epoch_s + 86399) / 86400);
    int64_t secs = epoch_s - days * 86400;
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp < 10 ? mp + 3 : mp - 9;
    out->year = (int32_t)(y + (m <= 2));
    out->month = (uint8_t)m;
    out->day = (uint8_t)d;
    out->hour = (uint8_t)(secs / 3600);
    out->minute = (uint8_t)((secs / 60) % 60);
    out->second = (uint8_t)(secs % 60);
    int64_t wd = (days + 4) % 7; /* 1970-01-01 was a Thursday */
    out->weekday = (uint8_t)(wd < 0 ? wd + 7 : wd);
}

void giii_clock_init(giii_clock_t *c, const giii_platform_t *platform)
{
    memset(c, 0, sizeof(*c));
    c->platform = platform;
    c->source = GIII_TIME_UNKNOWN;
    c->drift_ppm = 20;
    c->jump_threshold_s = 2;
    (void)snprintf(c->tz.name, sizeof(c->tz.name), "UTC");
    giii_tz_fixed(&c->rule, 0, "UTC");
}

int64_t giii_clock_mono_us(const giii_clock_t *c)
{
    return c->platform->monotonic_us(c->platform->ctx);
}

giii_wall_t giii_clock_wall(const giii_clock_t *c)
{
    int64_t mono = giii_clock_mono_us(c);
    int64_t us = c->base_epoch_us + (mono - c->base_mono_us);
    giii_wall_t w;
    w.epoch_s = us >= 0 ? us / 1000000 : -((-us + 999999) / 1000000);
    w.micros = (int32_t)(us - w.epoch_s * 1000000);
    w.source = c->source;
    int64_t since_s = (mono - c->set_mono_us) / 1000000;
    uint64_t drift = (uint64_t)(since_s < 0 ? 0 : since_s) * c->drift_ppm / 1000000u;
    w.uncertainty_s = c->source == GIII_TIME_UNKNOWN
                          ? UINT32_MAX
                          : (uint32_t)(drift > 0xFFFFFFF ? 0xFFFFFFF : drift + 1);
    return w;
}

static void notify(giii_clock_t *c, const giii_time_change_t *ch)
{
    c->changes++;
    for (int i = 0; i < GIII_CLOCK_LISTENERS; i++) {
        if (c->listeners[i] != NULL) {
            c->listeners[i](c->listener_ctx[i], ch);
        }
    }
}

giii_err_t giii_clock_set(giii_clock_t *c, int64_t epoch_s, int32_t micros, uint8_t source)
{
    if (source > GIII_TIME_NETWORK || micros < 0 || micros > 999999 || epoch_s < 0 ||
        epoch_s > 253402300799LL /* 9999-12-31 */) {
        return GIII_ERR_INVALID_ARG;
    }
    /* An RTC reading never overrides what the owner or the network set in this boot. */
    if (source == GIII_TIME_RTC && c->source > GIII_TIME_RTC) {
        return GIII_ERR_DENIED;
    }
    giii_wall_t before = giii_clock_wall(c);
    int64_t mono = giii_clock_mono_us(c);
    c->base_mono_us = mono;
    c->base_epoch_us = epoch_s * 1000000 + micros;
    uint8_t old_source = c->source;
    c->source = source;
    c->set_mono_us = mono;
    int64_t delta = epoch_s - before.epoch_s;
    if (old_source == GIII_TIME_UNKNOWN || delta > c->jump_threshold_s ||
        delta < -c->jump_threshold_s) {
        giii_time_change_t ch = {.old_epoch_s = before.epoch_s,
                                 .new_epoch_s = epoch_s,
                                 .delta_s = delta,
                                 .old_source = old_source,
                                 .new_source = source};
        notify(c, &ch);
    }
    return GIII_OK;
}

void giii_clock_invalidate(giii_clock_t *c)
{
    if (c->source != GIII_TIME_UNKNOWN) {
        giii_wall_t w = giii_clock_wall(c);
        c->source = GIII_TIME_UNKNOWN;
        giii_time_change_t ch = {.old_epoch_s = w.epoch_s,
                                 .new_epoch_s = w.epoch_s,
                                 .old_source = w.source,
                                 .new_source = GIII_TIME_UNKNOWN};
        notify(c, &ch);
    }
}

/* Installs a new rule and reports it if the zone differs from the old one. */
static bool same_date(const giii_tz_date_t *a, const giii_tz_date_t *b)
{
    return a->kind == b->kind && a->month == b->month && a->week == b->week && a->wday == b->wday &&
           a->yday == b->yday && a->time_s == b->time_s;
}

/* Member by member: the struct has padding, so memcmp could see a difference that is not one. */
static bool same_rule(const giii_tzrule_t *a, const giii_tzrule_t *b)
{
    return a->dst == b->dst && strcmp(a->std_name, b->std_name) == 0 &&
           strcmp(a->dst_name, b->dst_name) == 0 && a->std_off_s == b->std_off_s &&
           a->dst_off_s == b->dst_off_s && same_date(&a->start, &b->start) &&
           same_date(&a->end, &b->end);
}

static void zone_changed(giii_clock_t *c, const giii_tzrule_t *rule)
{
    giii_wall_t w = giii_clock_wall(c);
    giii_time_change_t ch = {.old_epoch_s = w.epoch_s,
                             .new_epoch_s = w.epoch_s,
                             .old_source = w.source,
                             .new_source = w.source,
                             .kind = GIII_TIME_CHANGE_ZONE,
                             .old_offset_s = giii_tz_offset_at(&c->rule, w.epoch_s, NULL),
                             .new_offset_s = giii_tz_offset_at(rule, w.epoch_s, NULL)};
    bool differs = !same_rule(&c->rule, rule);
    c->rule = *rule;
    c->tz.offset_min = (int16_t)(rule->std_off_s / 60);
    c->zone_off_s = ch.new_offset_s;
    c->zone_seen = w.source != GIII_TIME_UNKNOWN;
    if (differs) {
        notify(c, &ch);
    }
}

giii_err_t giii_clock_set_tz(giii_clock_t *c, int16_t offset_min, const char *name)
{
    if (offset_min < -720 || offset_min > 840) {
        return GIII_ERR_INVALID_ARG;
    }
    char label[sizeof(c->tz.name)];
    if (name != NULL && name[0] != '\0') {
        (void)snprintf(label, sizeof(label), "%s", name);
    } else {
        int a = offset_min < 0 ? -offset_min : offset_min;
        (void)snprintf(label, sizeof(label), "UTC%c%02d:%02d", offset_min < 0 ? '-' : '+', a / 60,
                       a % 60);
    }
    giii_tzrule_t rule;
    giii_tz_fixed(&rule, offset_min * 60, label);
    memcpy(c->tz.name, label, sizeof(label));
    zone_changed(c, &rule);
    return GIII_OK;
}

giii_tz_err_t giii_clock_set_tz_posix(giii_clock_t *c, const char *posix)
{
    giii_tzrule_t rule;
    giii_tz_err_t err = giii_tz_parse(posix, &rule);
    if (err == GIII_TZ_OK) {
        (void)snprintf(c->tz.name, sizeof(c->tz.name), "%s", rule.std_name);
        zone_changed(c, &rule);
    }
    return err;
}

void giii_clock_local(const giii_clock_t *c, int64_t epoch_s, giii_civil_t *out)
{
    giii_epoch_to_civil(epoch_s + giii_tz_offset_at(&c->rule, epoch_s, NULL), out);
}

void giii_clock_tz_at(const giii_clock_t *c, int64_t epoch_s, giii_tz_t *out, bool *is_dst)
{
    bool dst;
    int32_t off = giii_tz_offset_at(&c->rule, epoch_s, &dst);
    out->offset_min = (int16_t)(off / 60);
    (void)snprintf(out->name, sizeof(out->name), "%s", dst ? c->rule.dst_name : c->rule.std_name);
    if (is_dst != NULL) {
        *is_dst = dst;
    }
}

giii_err_t giii_clock_local_to_epoch(const giii_clock_t *c, const giii_civil_t *local,
                                     int64_t *epoch_s, giii_tz_fold_t *fold)
{
    if (!giii_civil_valid(local)) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_tz_fold_t f = giii_tz_local_to_utc(&c->rule, giii_civil_to_epoch(local), epoch_s);
    if (fold != NULL) {
        *fold = f;
    }
    return GIII_OK;
}

bool giii_clock_poll_zone(giii_clock_t *c)
{
    giii_wall_t w = giii_clock_wall(c);
    if (w.source == GIII_TIME_UNKNOWN) {
        c->zone_seen = false;
        return false;
    }
    int32_t off = giii_tz_offset_at(&c->rule, w.epoch_s, NULL);
    bool changed = c->zone_seen && off != c->zone_off_s;
    if (changed) {
        giii_time_change_t ch = {.old_epoch_s = w.epoch_s,
                                 .new_epoch_s = w.epoch_s,
                                 .old_source = w.source,
                                 .new_source = w.source,
                                 .kind = GIII_TIME_CHANGE_ZONE,
                                 .old_offset_s = c->zone_off_s,
                                 .new_offset_s = off};
        c->zone_off_s = off;
        notify(c, &ch);
    }
    c->zone_off_s = off;
    c->zone_seen = true;
    return changed;
}

giii_err_t giii_clock_listen(giii_clock_t *c, void (*fn)(void *ctx, const giii_time_change_t *ch),
                             void *ctx)
{
    for (int i = 0; i < GIII_CLOCK_LISTENERS; i++) {
        if (c->listeners[i] == NULL) {
            c->listeners[i] = fn;
            c->listener_ctx[i] = ctx;
            return GIII_OK;
        }
    }
    return GIII_ERR_NO_SPACE;
}

/* --- checkpoints ---------------------------------------------------------------- */

void giii_checkpoint_take(const giii_clock_t *c, uint32_t boot_id, giii_checkpoint_t *out)
{
    memset(out, 0, sizeof(*out));
    giii_wall_t w = giii_clock_wall(c);
    out->magic = CHECKPOINT_MAGIC;
    out->boot_id = boot_id;
    out->mono_us = giii_clock_mono_us(c);
    out->epoch_s = w.epoch_s;
    out->source = w.source;
}

giii_elapsed_t giii_elapsed_since(const giii_clock_t *c, uint32_t boot_id,
                                  const giii_checkpoint_t *cp, int64_t large_jump_s)
{
    giii_elapsed_t e = {0, GIII_ELAPSED_UNKNOWN, 0};
    if (cp == NULL || cp->magic != CHECKPOINT_MAGIC) {
        e.flags = GIII_ELAPSED_NOT_SET;
        return e;
    }
    if (cp->boot_id == boot_id) {
        int64_t d = giii_clock_mono_us(c) - cp->mono_us;
        e.elapsed_s = d > 0 ? d / 1000000 : 0;
        e.quality = GIII_ELAPSED_EXACT;
    } else {
        giii_wall_t w = giii_clock_wall(c);
        if (cp->source == GIII_TIME_UNKNOWN) {
            e.flags |= GIII_ELAPSED_NOT_SET;
        }
        if (w.source == GIII_TIME_UNKNOWN) {
            e.flags |= GIII_ELAPSED_RTC_LOST;
        }
        if (e.flags == 0) {
            int64_t d = w.epoch_s - cp->epoch_s;
            if (d < 0) {
                e.flags |= GIII_ELAPSED_BACKWARDS; /* never negative progress */
            } else {
                e.elapsed_s = d;
                e.quality = GIII_ELAPSED_WALL;
            }
        }
    }
    if (large_jump_s > 0 && e.elapsed_s > large_jump_s) {
        e.flags |= GIII_ELAPSED_LARGE_JUMP;
    }
    return e;
}
