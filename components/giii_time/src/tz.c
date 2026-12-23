#include <string.h>

#include "giii/time/clock.h"
#include "giii/time/tz.h"

#define OFF_MIN (-12 * 3600) /* east of UTC */
#define OFF_MAX (14 * 3600)
#define TIME_MAX (167 * 3600)

const char *giii_tz_err_name(giii_tz_err_t err)
{
    switch (err) {
    case GIII_TZ_OK:
        return "ok";
    case GIII_TZ_ERR_EMPTY:
        return "empty";
    case GIII_TZ_ERR_TOO_LONG:
        return "too_long";
    case GIII_TZ_ERR_BAD_NAME:
        return "bad_name";
    case GIII_TZ_ERR_BAD_OFFSET:
        return "bad_offset";
    case GIII_TZ_ERR_OFFSET_RANGE:
        return "offset_range";
    case GIII_TZ_ERR_BAD_RULE:
        return "bad_rule";
    case GIII_TZ_ERR_RULE_RANGE:
        return "rule_range";
    case GIII_TZ_ERR_NO_RULE:
        return "no_rule";
    case GIII_TZ_ERR_TRAILING:
        return "trailing";
    }
    return "unknown";
}

void giii_tz_fixed(giii_tzrule_t *tz, int32_t offset_s, const char *name)
{
    memset(tz, 0, sizeof(*tz));
    tz->std_off_s = tz->dst_off_s = offset_s;
    if (name != NULL) {
        strncpy(tz->std_name, name, GIII_TZ_NAME_MAX);
    }
}

/* --- parser --------------------------------------------------------------------- */

typedef struct {
    const char *p;
} cursor_t;

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool is_alpha(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* 1..max_digits decimal digits, and no more. */
static bool number(cursor_t *c, int max_digits, int32_t *out)
{
    int n = 0;
    int32_t v = 0;
    while (is_digit(*c->p) && n < max_digits) {
        v = v * 10 + (*c->p++ - '0');
        n++;
    }
    if (n == 0 || is_digit(*c->p)) {
        return false;
    }
    *out = v;
    return true;
}

static giii_tz_err_t name(cursor_t *c, char *out)
{
    const char *s = c->p;
    size_t n = 0;
    if (*s == '<') {
        s++;
        while (is_alpha(s[n]) || is_digit(s[n]) || s[n] == '+' || s[n] == '-') {
            n++;
        }
        if (s[n] != '>' || n < 3 || n > GIII_TZ_NAME_MAX) {
            return GIII_TZ_ERR_BAD_NAME;
        }
        c->p = s + n + 1;
    } else {
        while (is_alpha(s[n])) {
            n++;
        }
        if (n < 3 || n > GIII_TZ_NAME_MAX) {
            return GIII_TZ_ERR_BAD_NAME;
        }
        c->p = s + n;
    }
    memcpy(out, s, n);
    out[n] = '\0';
    return GIII_TZ_OK;
}

/* Two digits exactly, after a ':'. */
static bool two_digits(cursor_t *c, int32_t *out)
{
    if (!is_digit(c->p[0]) || !is_digit(c->p[1]) || is_digit(c->p[2])) {
        return false;
    }
    *out = (c->p[0] - '0') * 10 + (c->p[1] - '0');
    c->p += 2;
    return true;
}

/*
 * [+-]hh[:mm[:ss]] as seconds, sign applied. A zone offset has 2 hour digits
 * and a rule time has 3 (up to 167 h), hence the parameters.
 */
static giii_tz_err_t hms(cursor_t *c, int hour_digits, int32_t max_s, int32_t *out)
{
    int sign = 1;
    if (*c->p == '+' || *c->p == '-') {
        sign = *c->p == '-' ? -1 : 1;
        c->p++;
    }
    int32_t h, m = 0, s = 0;
    if (!number(c, hour_digits, &h)) {
        return GIII_TZ_ERR_BAD_OFFSET;
    }
    if (*c->p == ':') {
        c->p++;
        if (!two_digits(c, &m)) {
            return GIII_TZ_ERR_BAD_OFFSET;
        }
        if (*c->p == ':') {
            c->p++;
            if (!two_digits(c, &s)) {
                return GIII_TZ_ERR_BAD_OFFSET;
            }
        }
    }
    if (m > 59 || s > 59 || h * 3600 + m * 60 + s > max_s) {
        return GIII_TZ_ERR_OFFSET_RANGE;
    }
    *out = sign * (h * 3600 + m * 60 + s);
    return GIII_TZ_OK;
}

/* A zone offset in the POSIX sign (positive = west); returned east-positive. */
static giii_tz_err_t zone_offset(cursor_t *c, int32_t *east)
{
    int32_t west;
    giii_tz_err_t err = hms(c, 2, 24 * 3600, &west);
    if (err != GIII_TZ_OK) {
        return err;
    }
    *east = -west;
    return *east < OFF_MIN || *east > OFF_MAX ? GIII_TZ_ERR_OFFSET_RANGE : GIII_TZ_OK;
}

static giii_tz_err_t rule_date(cursor_t *c, giii_tz_date_t *d)
{
    memset(d, 0, sizeof(*d));
    d->time_s = 2 * 3600;
    int32_t a, b, w;
    if (*c->p == 'M') {
        c->p++;
        if (!number(c, 2, &a) || *c->p != '.') {
            return GIII_TZ_ERR_BAD_RULE;
        }
        c->p++;
        if (!number(c, 1, &b) || *c->p != '.') {
            return GIII_TZ_ERR_BAD_RULE;
        }
        c->p++;
        if (!number(c, 1, &w)) {
            return GIII_TZ_ERR_BAD_RULE;
        }
        if (a < 1 || a > 12 || b < 1 || b > 5 || w > 6) {
            return GIII_TZ_ERR_RULE_RANGE;
        }
        d->kind = GIII_TZ_DATE_MONTH;
        d->month = (uint8_t)a;
        d->week = (uint8_t)b;
        d->wday = (uint8_t)w;
    } else {
        bool julian = *c->p == 'J';
        if (julian) {
            c->p++;
        }
        if (!number(c, 3, &a)) {
            return GIII_TZ_ERR_BAD_RULE;
        }
        if (a > 365 || (julian && a < 1)) {
            return GIII_TZ_ERR_RULE_RANGE;
        }
        d->kind = julian ? GIII_TZ_DATE_JULIAN1 : GIII_TZ_DATE_JULIAN0;
        d->yday = (uint16_t)a;
    }
    if (*c->p == '/') {
        c->p++;
        giii_tz_err_t err = hms(c, 3, TIME_MAX, &d->time_s);
        if (err == GIII_TZ_ERR_BAD_OFFSET) {
            return GIII_TZ_ERR_BAD_RULE;
        }
        if (err != GIII_TZ_OK) {
            return GIII_TZ_ERR_RULE_RANGE;
        }
    }
    return GIII_TZ_OK;
}

giii_tz_err_t giii_tz_parse(const char *s, giii_tzrule_t *out)
{
    if (s == NULL || s[0] == '\0') {
        return GIII_TZ_ERR_EMPTY;
    }
    if (memchr(s, '\0', GIII_TZ_STRING_MAX + 1) == NULL) {
        return GIII_TZ_ERR_TOO_LONG;
    }
    giii_tzrule_t tz;
    memset(&tz, 0, sizeof(tz));
    cursor_t c = {s};
    giii_tz_err_t err = name(&c, tz.std_name);
    if (err == GIII_TZ_OK) {
        err = zone_offset(&c, &tz.std_off_s);
    }
    if (err != GIII_TZ_OK) {
        return err;
    }
    tz.dst_off_s = tz.std_off_s;
    if (*c.p != '\0' && *c.p != ',') {
        tz.dst = true;
        err = name(&c, tz.dst_name);
        if (err != GIII_TZ_OK) {
            return err;
        }
        tz.dst_off_s = tz.std_off_s + 3600;
        if (*c.p != '\0' && *c.p != ',') {
            err = zone_offset(&c, &tz.dst_off_s);
            if (err != GIII_TZ_OK) {
                return err;
            }
        }
        if (*c.p == '\0') {
            return GIII_TZ_ERR_NO_RULE;
        }
    }
    if (*c.p == ',') {
        if (!tz.dst) {
            return GIII_TZ_ERR_TRAILING;
        }
        c.p++;
        err = rule_date(&c, &tz.start);
        if (err != GIII_TZ_OK) {
            return err;
        }
        if (*c.p++ != ',') {
            return GIII_TZ_ERR_NO_RULE;
        }
        err = rule_date(&c, &tz.end);
        if (err != GIII_TZ_OK) {
            return err;
        }
    }
    if (*c.p != '\0') {
        return GIII_TZ_ERR_TRAILING;
    }
    *out = tz;
    return GIII_TZ_OK;
}

/* --- offsets -------------------------------------------------------------------- */

static int64_t days_of(int32_t year, uint8_t month, uint8_t day)
{
    giii_civil_t c = {.year = year, .month = month, .day = day};
    return giii_civil_to_epoch(&c) / 86400;
}

/* Wall seconds (since 1970, read as if UTC) at which `d` switches in `year`. */
static int64_t switch_wall(const giii_tz_date_t *d, int32_t year)
{
    int64_t jan1 = days_of(year, 1, 1);
    int64_t day;
    if (d->kind == GIII_TZ_DATE_MONTH) {
        int64_t first = days_of(year, d->month, 1);
        int64_t next = d->month == 12 ? days_of(year + 1, 1, 1) : days_of(year, d->month + 1, 1);
        int64_t wd = (first + 4) % 7; /* 1970-01-01 was a Thursday */
        wd = wd < 0 ? wd + 7 : wd;
        day = first + (d->wday - wd + 7) % 7 + (int64_t)(d->week - 1) * 7;
        while (day >= next) {
            day -= 7; /* week 5 means "the last one" */
        }
    } else {
        bool skip_feb29 = d->kind == GIII_TZ_DATE_JULIAN1 && d->yday >= 60 &&
                          days_of(year + 1, 1, 1) - jan1 == 366;
        day = jan1 + d->yday - (d->kind == GIII_TZ_DATE_JULIAN1 ? 1 : 0) + (skip_feb29 ? 1 : 0);
    }
    return day * 86400 + d->time_s;
}

/*
 * The latest switch at or before `utc_s`. The switches of the previous, the
 * current and the next year are compared: a rule time of up to 167 h can land
 * in a neighbouring year. Returns false if there is none.
 */
static bool last_switch(const giii_tzrule_t *tz, int64_t utc_s, int64_t *when, bool *to_dst)
{
    giii_civil_t c;
    giii_epoch_to_civil(utc_s + tz->std_off_s, &c);
    bool found = false;
    for (int32_t y = c.year - 1; y <= c.year + 1; y++) {
        for (int k = 0; k < 2; k++) {
            int64_t t = k == 0 ? switch_wall(&tz->start, y) - tz->std_off_s
                               : switch_wall(&tz->end, y) - tz->dst_off_s;
            if (t <= utc_s && (!found || t >= *when)) {
                found = true;
                *when = t;
                *to_dst = k == 0;
            }
        }
    }
    return found;
}

int32_t giii_tz_offset_at(const giii_tzrule_t *tz, int64_t utc_s, bool *is_dst)
{
    int64_t when;
    bool to_dst = false;
    bool dst = tz->dst && last_switch(tz, utc_s, &when, &to_dst) && to_dst;
    if (is_dst != NULL) {
        *is_dst = dst;
    }
    return dst ? tz->dst_off_s : tz->std_off_s;
}

giii_tz_fold_t giii_tz_local_to_utc(const giii_tzrule_t *tz, int64_t local_s, int64_t *utc_s)
{
    int64_t u_std = local_s - tz->std_off_s;
    if (!tz->dst || tz->dst_off_s == tz->std_off_s) {
        *utc_s = u_std;
        return GIII_TZ_UNIQUE;
    }
    int64_t u_dst = local_s - tz->dst_off_s;
    bool ok_std = giii_tz_offset_at(tz, u_std, NULL) == tz->std_off_s;
    bool ok_dst = giii_tz_offset_at(tz, u_dst, NULL) == tz->dst_off_s;
    if (ok_std && ok_dst) {
        *utc_s = u_std < u_dst ? u_std : u_dst;
        return GIII_TZ_OVERLAP;
    }
    if (ok_std || ok_dst) {
        *utc_s = ok_std ? u_std : u_dst;
        return GIII_TZ_UNIQUE;
    }
    int64_t when = 0;
    bool to_dst;
    (void)last_switch(tz, u_std > u_dst ? u_std : u_dst, &when, &to_dst);
    *utc_s = when;
    return GIII_TZ_GAP;
}
