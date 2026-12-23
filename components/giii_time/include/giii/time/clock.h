/*
 * Time (#18): monotonic time, wall time with an explicit confidence, the
 * timezone, civil conversion and change events.
 *
 * Monotonic time (giii_platform monotonic_us) never jumps and restarts at
 * boot. Wall time is "epoch seconds UTC + how sure we are": the RTC may have
 * lost power (BM8563 VL flag), the user may have typed it, the network may
 * have set it (#17). Every jump of the wall clock is an event, so apps never
 * have to guess why time moved.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/types.h"
#include "giii/platform.h"
#include "giii/time/tz.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_TIME_UNKNOWN = 0, /* never set, or the RTC lost power: do not trust */
    GIII_TIME_RTC = 1,     /* read from a RTC that kept running since it was last set */
    GIII_TIME_USER = 2,    /* typed by the owner */
    GIII_TIME_NETWORK = 3, /* SNTP / phone (#17) */
} giii_time_source_t;

typedef struct {
    int64_t epoch_s;        /* UTC seconds since 1970-01-01 */
    int32_t micros;         /* 0..999999 */
    uint8_t source;         /* giii_time_source_t */
    uint32_t uncertainty_s; /* estimated error bound (drift since the last trusted set) */
} giii_wall_t;

typedef struct {
    int16_t offset_min; /* local = UTC + offset, -720..840 */
    char name[16];      /* "JST", "UTC+05:30" */
} giii_tz_t;
/* A zone with daylight saving time is a giii_tzrule_t (tz.h); giii_tz_t is its offset at one
 * instant. */

typedef struct {
    int32_t year; /* 1970..9999 */
    uint8_t month, day, hour, minute, second;
    uint8_t weekday; /* 0 = Sunday */
} giii_civil_t;

/* Civil <-> epoch (proleptic Gregorian, UTC). */
int64_t giii_civil_to_epoch(const giii_civil_t *c);
void giii_epoch_to_civil(int64_t epoch_s, giii_civil_t *out);
bool giii_civil_valid(const giii_civil_t *c);

#define GIII_TIME_CHANGE_JUMP 0 /* the wall clock moved, or its source changed */
#define GIII_TIME_CHANGE_ZONE 1 /* the UTC offset changed: a DST switch, or another timezone */

typedef struct {
    int64_t old_epoch_s;
    int64_t new_epoch_s;
    int64_t delta_s; /* new - old (negative: the clock went back); 0 for a ZONE change */
    uint8_t old_source, new_source;
    uint8_t kind;                       /* GIII_TIME_CHANGE_* */
    int32_t old_offset_s, new_offset_s; /* ZONE only: UTC offsets before and after */
} giii_time_change_t;

#define GIII_CLOCK_LISTENERS 4

typedef struct {
    const giii_platform_t *platform;
    /* wall = base_epoch_us + (monotonic - base_mono_us) */
    int64_t base_epoch_us;
    int64_t base_mono_us;
    uint8_t source;
    int64_t set_mono_us; /* when the source last set the clock */
    uint32_t drift_ppm;  /* for the uncertainty estimate (BM8563 crystal: ~20 ppm assumed) */
    giii_tz_t tz;        /* the standard offset and name (what set_tz / set_tz_posix gave) */
    giii_tzrule_t rule;  /* what every local-time conversion uses */
    int32_t zone_off_s;  /* offset last reported, to notice a DST switch (poll_zone) */
    bool zone_seen;
    int64_t jump_threshold_s; /* smaller corrections are not reported as changes */
    void (*listeners[GIII_CLOCK_LISTENERS])(void *ctx, const giii_time_change_t *c);
    void *listener_ctx[GIII_CLOCK_LISTENERS];
    uint32_t changes;
} giii_clock_t;

void giii_clock_init(giii_clock_t *c, const giii_platform_t *platform);
int64_t giii_clock_mono_us(const giii_clock_t *c);
giii_wall_t giii_clock_wall(const giii_clock_t *c);
/*
 * Sets the wall clock from a source. A less trusted source never overrides a
 * more trusted one that is still fresh (an unknown RTC cannot undo a network
 * set). Returns GIII_ERR_DENIED in that case.
 */
giii_err_t giii_clock_set(giii_clock_t *c, int64_t epoch_s, int32_t micros, uint8_t source);
/* Forget the wall time (e.g. the RTC reports it lost power). */
void giii_clock_invalidate(giii_clock_t *c);
/* A fixed offset (no daylight saving time). */
giii_err_t giii_clock_set_tz(giii_clock_t *c, int16_t offset_min, const char *name);
/*
 * A POSIX TZ string with daylight saving time ("EST5EDT,M3.2.0,M11.1.0"); see
 * tz.h. On error the timezone is unchanged. A change of rule is a ZONE event.
 */
giii_tz_err_t giii_clock_set_tz_posix(giii_clock_t *c, const char *posix);
/* Local civil time of `epoch_s` (the DST rule of the timezone applies). */
void giii_clock_local(const giii_clock_t *c, int64_t epoch_s, giii_civil_t *out);
/* The offset and the abbreviation in force at `epoch_s` (offset rounded to minutes). */
void giii_clock_tz_at(const giii_clock_t *c, int64_t epoch_s, giii_tz_t *out, bool *is_dst);
/*
 * Local civil time to epoch seconds. A time inside a DST gap becomes the end
 * of the gap and one inside an overlap its first occurrence (tz.h). `fold`
 * (may be NULL) says which case happened. GIII_ERR_INVALID_ARG for an invalid
 * civil time.
 */
giii_err_t giii_clock_local_to_epoch(const giii_clock_t *c, const giii_civil_t *local,
                                     int64_t *epoch_s, giii_tz_fold_t *fold);
/*
 * Reports a DST switch that happened since the last call (or set_tz) as one
 * ZONE change event. Call it when the device wakes or on a tick; the job
 * scheduler does. Returns true if an event was sent. Nothing while the wall
 * time is unknown.
 */
bool giii_clock_poll_zone(giii_clock_t *c);
giii_err_t giii_clock_listen(giii_clock_t *c, void (*fn)(void *ctx, const giii_time_change_t *ch),
                             void *ctx);

/* --- elapsed time across sleep / power loss (pets, timers) --------------------- */

typedef struct {
    uint32_t magic;
    uint32_t boot_id; /* changes on every boot */
    int64_t mono_us;  /* monotonic time of the checkpoint (same boot only) */
    int64_t epoch_s;  /* wall time of the checkpoint */
    uint8_t source;   /* wall source at the checkpoint */
    uint8_t reserved[3];
} giii_checkpoint_t;

typedef enum {
    GIII_ELAPSED_EXACT = 0,   /* same boot: monotonic time, cannot be wrong */
    GIII_ELAPSED_WALL = 1,    /* across sleep / reboot from trusted wall time */
    GIII_ELAPSED_UNKNOWN = 2, /* no trustworthy way to know */
} giii_elapsed_quality_t;

#define GIII_ELAPSED_BACKWARDS 0x01  /* wall clock is before the checkpoint */
#define GIII_ELAPSED_LARGE_JUMP 0x02 /* more than the "long absence" limit */
#define GIII_ELAPSED_RTC_LOST 0x04   /* wall time is not trusted now */
#define GIII_ELAPSED_NOT_SET 0x08    /* the checkpoint had no trusted wall time */

typedef struct {
    int64_t elapsed_s; /* best estimate, never negative */
    uint8_t quality;   /* giii_elapsed_quality_t */
    uint8_t flags;     /* GIII_ELAPSED_* */
} giii_elapsed_t;

void giii_checkpoint_take(const giii_clock_t *c, uint32_t boot_id, giii_checkpoint_t *out);
/*
 * Elapsed time since a checkpoint. large_jump_s marks absences longer than
 * that (the game chooses: cap, ask, or apply). Store the new checkpoint in
 * the same save as the state it was applied to, so a crash cannot apply the
 * same elapsed time twice.
 */
giii_elapsed_t giii_elapsed_since(const giii_clock_t *c, uint32_t boot_id,
                                  const giii_checkpoint_t *cp, int64_t large_jump_s);

#ifdef __cplusplus
}
#endif
