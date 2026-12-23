/* SD lifecycle: a failed/absent card is never automatically formatted; only the owner's
 * explicit giii_sd_format() erases it. */
#pragma once
#include "giii/err.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum { GIII_SD_ABSENT, GIII_SD_MOUNTED, GIII_SD_EXPORTED, GIII_SD_FAILED } giii_sd_state_t;
typedef struct {
    giii_err_t (*mount)(void *ctx, bool *readonly);
    giii_err_t (*unmount)(void *ctx);
    giii_err_t (*expose)(void *ctx, bool on);
    void (*invalidate)(void *ctx);
    /* Writes a new empty FAT file system to the detached card. Optional. */
    giii_err_t (*format)(void *ctx);
    void *ctx;
} giii_sd_ops_t;
typedef struct {
    giii_sd_ops_t ops;
    giii_sd_state_t state;
    giii_err_t error;
    bool readonly;
    uint32_t epoch;
} giii_sd_t;
void giii_sd_init(giii_sd_t *sd, const giii_sd_ops_t *ops);
giii_err_t giii_sd_mount(giii_sd_t *sd);
giii_err_t giii_sd_export(giii_sd_t *sd);
giii_err_t giii_sd_finish(giii_sd_t *sd);
giii_err_t giii_sd_fault(giii_sd_t *sd, giii_err_t error);
giii_err_t giii_sd_access(const giii_sd_t *sd, bool write);
/* Erases the card (mounted, or present but unreadable) and mounts the empty file system.
 * Refused while the PC owns the card or when it is write-protected. */
giii_err_t giii_sd_format(giii_sd_t *sd);
