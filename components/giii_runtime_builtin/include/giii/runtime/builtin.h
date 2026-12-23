/*
 * Runtime adapter for apps compiled into the firmware (runtime "native-builtin").
 *
 * Builtin apps are trusted firmware code: not isolated and not interruptible.
 * The current SDK entry point is one-shot: giii_app_main() runs on START and
 * the app stops when it returns. Event-driven entry points arrive with the
 * runtime ABI work in #9 / #10 / #11.
 */
#pragma once

#include "giii/core/supervisor.h"
#include "giii/sdk.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*giii_builtin_main_fn)(const giii_app_args_t *args);

typedef struct {
    const char *id;
    giii_builtin_main_fn main;
} giii_builtin_app_t;

typedef struct {
    giii_supervisor_t *sup;
    const giii_builtin_app_t *apps;
    size_t count;
    giii_runtime_t runtime;
} giii_builtin_runtime_t;

void giii_builtin_runtime_init(giii_builtin_runtime_t *rt, giii_supervisor_t *sup,
                               const giii_builtin_app_t *apps, size_t count);

#ifdef __cplusplus
}
#endif
