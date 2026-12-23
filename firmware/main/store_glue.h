/*
 * Firmware side of the official index (#19): refresh while online, download in
 * a worker task, install on the OS task through the shared package manager.
 * The shell (#22) drives it through store_glue_request_install().
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "giii/storage/fs.h"
#include "giii/time/clock.h"

typedef struct {
    const giii_fs_t *sysfs; /* index cache + download staging */
    giii_clock_t *clock;
    bool (*online)(void);
} store_glue_config_t;

void store_glue_start(const store_glue_config_t *cfg);
void store_glue_poll(int64_t now_us); /* OS task */
bool store_glue_request_refresh(void);
/* Plans and queues the download; GIII_OK = started. How it ends is told to the owner
 * through shell_glue_notify() once it is installed (or failed). */
int store_glue_request_install(const char *id, bool replace);
#include "giii/index/index.h"
/* i-th catalog entry: 0, GIII_ERR_NOT_FOUND past the end, UNAVAILABLE without an index,
 * AGAIN while the worker holds it. OS task. */
int store_glue_catalog(uint32_t i, giii_idx_entry_t *out);
