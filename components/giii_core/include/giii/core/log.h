/*
 * Structured OS event log: fixed-size ring of records with a code, owner and
 * two integer arguments. Never stores app payloads, credentials or media, so
 * it can be exported for diagnostics as-is (#6 「ログ…に認証情報を含めない」).
 */
#pragma once

#include "giii/core/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_LOG_LVL_ERROR = 0,
    GIII_LOG_LVL_WARN = 1,
    GIII_LOG_LVL_INFO = 2,
    GIII_LOG_LVL_DEBUG = 3,
} giii_log_level_core_t;

#define GIII_LOG_TEXT_MAX 40

typedef struct {
    int64_t t_us;
    uint32_t seq;
    uint8_t level;
    giii_owner_t owner;
    uint16_t code; /* giii_logcode_t */
    int32_t a;
    int32_t b;
    char text[GIII_LOG_TEXT_MAX]; /* short identifier such as a package id */
} giii_log_rec_t;

typedef enum {
    GIII_LC_BOOT = 1,
    GIII_LC_APP_STATE = 2,      /* a = from, b = to */
    GIII_LC_APP_FAULT = 3,      /* a = giii_err_t */
    GIII_LC_LEAK_RECLAIMED = 4, /* a = handle type, b = count */
    GIII_LC_LEASE = 5,          /* a = resource, b = notify kind */
    GIII_LC_STOP_TIMEOUT = 6,
    GIII_LC_SAFE_REBOOT = 7,
    GIII_LC_SLOW_HANDLER = 8, /* a = microseconds */
    GIII_LC_EVENTS_DROPPED = 9,
    GIII_LC_PERMISSION = 10, /* a = permission bit, b = granted(1)/revoked(0) */
    GIII_LC_LAUNCH_REFUSED = 11,
    GIII_LC_HOME = 12,
    GIII_LC_INTENT = 13,
} giii_logcode_t;

typedef struct {
    giii_log_rec_t *recs;
    uint16_t capacity;
    uint16_t next;
    uint32_t seq;
    uint8_t min_level;
} giii_log_t;

void giii_log_init(giii_log_t *log, giii_log_rec_t *recs, uint16_t capacity);
void giii_log_add(giii_log_t *log, int64_t t_us, uint8_t level, giii_owner_t owner, uint16_t code,
                  int32_t a, int32_t b, const char *text);
/* Copies up to max records, oldest first; returns the number copied. */
size_t giii_log_read(const giii_log_t *log, giii_log_rec_t *out, size_t max);
/* Finds the newest record with `code` (and owner unless GIII_OWNER_NONE). */
const giii_log_rec_t *giii_log_find_last(const giii_log_t *log, uint16_t code, giii_owner_t owner);

#ifdef __cplusplus
}
#endif
