/*
 * Timezone rules (#18): fixed offsets and POSIX TZ strings with daylight
 * saving time ("JST-9", "EST5EDT,M3.2.0,M11.1.0", "<+0330>-3:30").
 *
 * Offsets here are seconds EAST of UTC (local = UTC + offset), the opposite
 * sign of the POSIX string. Only POSIX strings are understood; tzdata names
 * ("America/New_York") are not, and one rule is applied to every year (the
 * history of past rule changes is not modelled).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_TZ_STRING_MAX 79 /* longest accepted POSIX TZ string */
#define GIII_TZ_NAME_MAX 11   /* longest abbreviation */

typedef enum {
    GIII_TZ_OK = 0,
    GIII_TZ_ERR_EMPTY,        /* null or empty string */
    GIII_TZ_ERR_TOO_LONG,     /* more than GIII_TZ_STRING_MAX bytes */
    GIII_TZ_ERR_BAD_NAME,     /* not 3..11 letters, or <3..11 of [A-Za-z0-9+-]> */
    GIII_TZ_ERR_BAD_OFFSET,   /* [+-]hh[:mm[:ss]] expected */
    GIII_TZ_ERR_OFFSET_RANGE, /* outside -12:00..+14:00 east of UTC, or minutes/seconds > 59 */
    GIII_TZ_ERR_BAD_RULE,     /* Mm.w.d, Jn or n (with an optional /time) expected */
    GIII_TZ_ERR_RULE_RANGE,   /* month 1..12, week 1..5, day 0..6, Jn 1..365, n 0..365, time +-167 h
                               */
    GIII_TZ_ERR_NO_RULE,  /* a DST name without ",start,end" (the default rule is not guessed) */
    GIII_TZ_ERR_TRAILING, /* garbage after a complete string, or rules without a DST name */
} giii_tz_err_t;

const char *giii_tz_err_name(giii_tz_err_t err);

typedef enum {
    GIII_TZ_DATE_MONTH = 0,   /* Mm.w.d: weekday d of week w (5 = last) of month m */
    GIII_TZ_DATE_JULIAN1 = 1, /* Jn: day 1..365, February 29 is never counted */
    GIII_TZ_DATE_JULIAN0 = 2, /* n: day 0..365, February 29 is counted */
} giii_tz_date_kind_t;

typedef struct {
    uint8_t kind; /* giii_tz_date_kind_t */
    uint8_t month, week, wday;
    uint16_t yday;
    int32_t time_s; /* wall time of the switch, before it happens; default 02:00 */
} giii_tz_date_t;

typedef struct {
    bool dst; /* false: a fixed offset */
    char std_name[GIII_TZ_NAME_MAX + 1], dst_name[GIII_TZ_NAME_MAX + 1];
    int32_t std_off_s, dst_off_s;
    giii_tz_date_t start, end; /* standard -> DST, DST -> standard */
} giii_tzrule_t;

/* A fixed offset; `name` may be NULL. */
void giii_tz_fixed(giii_tzrule_t *tz, int32_t offset_s, const char *name);
/*
 * Strict, bounded parser: only a complete valid string is accepted and `out`
 * is untouched on error. A DST zone needs both rules; its offset defaults to
 * standard + 1 h.
 */
giii_tz_err_t giii_tz_parse(const char *s, giii_tzrule_t *out);

/* UTC offset in force at a UTC instant (and whether it is the DST one). */
int32_t giii_tz_offset_at(const giii_tzrule_t *tz, int64_t utc_s, bool *is_dst);

typedef enum {
    GIII_TZ_UNIQUE = 0, /* the local time happens exactly once */
    GIII_TZ_GAP = 1,    /* skipped by a spring-forward switch: it never happens */
    GIII_TZ_OVERLAP = 2 /* repeated by a fall-back switch: it happens twice */
} giii_tz_fold_t;

/*
 * Local wall seconds (since 1970, read as if UTC) to a UTC instant.
 * Deterministic rules:
 *  - GAP: the result is the switch itself, the first instant after the gap, so
 *    02:30 in a skipped 02:00..03:00 hour is 03:00. Order is preserved.
 *  - OVERLAP: the first of the two occurrences (before the switch).
 */
giii_tz_fold_t giii_tz_local_to_utc(const giii_tzrule_t *tz, int64_t local_s, int64_t *utc_s);

#ifdef __cplusplus
}
#endif
