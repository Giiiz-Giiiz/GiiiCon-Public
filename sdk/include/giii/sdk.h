/*
 * GiiiCon SDK — public API (Experimental).
 *
 * Every declaration here is part of the public ABI and is tracked in
 * sdk/abi/public_api.json; `giii abi check` fails CI when this header drifts
 * from that baseline. While the major version is 0 the whole surface is
 * Experimental (#31): it may change, but only together with a version bump and
 * an updated baseline, never silently.
 *
 * The execution model (WASM / Lua / native, ADR-002) is not chosen yet, so an
 * app is currently a C entry point that the host runner or the firmware calls.
 */
#ifndef GIII_SDK_H
#define GIII_SDK_H

#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_SDK_VERSION_MAJOR 0
#define GIII_SDK_VERSION_MINOR 2
#define GIII_SDK_VERSION_PATCH 1
#define GIII_SDK_VERSION                                                                           \
    ((GIII_SDK_VERSION_MAJOR << 16) | (GIII_SDK_VERSION_MINOR << 8) | GIII_SDK_VERSION_PATCH)

#if defined(__GNUC__)
#define GIII_PRINTF_LIKE(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define GIII_PRINTF_LIKE(fmt, args)
#endif

typedef enum {
    GIII_LOG_ERROR = 0,
    GIII_LOG_WARN = 1,
    GIII_LOG_INFO = 2,
    GIII_LOG_DEBUG = 3,
} giii_log_level_t;

typedef struct {
    uint32_t sdk_version; /* GIII_SDK_VERSION the runtime implements */
    const char *app_id;   /* reverse-DNS id from the package manifest */
} giii_app_args_t;

/* Version of the SDK implemented by the running OS, encoded like GIII_SDK_VERSION. */
uint32_t giii_sdk_runtime_version(void);

/* Microseconds since boot; never goes backwards. */
int64_t giii_time_monotonic_us(void);

void giii_log(giii_log_level_t level, const char *fmt, ...) GIII_PRINTF_LIKE(2, 3);

/* Implemented by the app. Return 0 on success. */
int giii_app_main(const giii_app_args_t *args);

#ifdef __cplusplus
}
#endif

#endif /* GIII_SDK_H */
