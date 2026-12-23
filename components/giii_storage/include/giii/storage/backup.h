/*
 * Per-app backup / restore of private data (#7).
 *
 * A backup is one file: header (publisher, package id), entries (relative
 * path, size, CRC, bytes) and a trailing CRC over everything. It is written
 * as "<name>.part", synced, then renamed, so a torn backup is never mistaken
 * for a complete one. Restore verifies the whole file before touching the app
 * data, writes into staging and swaps directories; an interrupted swap is
 * repaired by giii_backup_reconcile() at mount.
 *
 * Only the app's private data area is included. Credentials live in the
 * separate secret store (NVS on the device) and are never part of a backup.
 */
#pragma once

#include "giii/storage/fs.h"
#include "giii/storage/path.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char package[65];
    char publisher[65];
    uint32_t entries;
    uint64_t bytes;
} giii_backup_info_t;

typedef enum {
    GIII_RESTORE_SAME_PUBLISHER = 0,
    /* The owner explicitly confirmed restoring data written by another publisher. */
    GIII_RESTORE_ALLOW_PUBLISHER_CHANGE = 1,
} giii_restore_policy_t;

typedef void (*giii_backup_entry_fn)(void *ctx, const char *rel, uint32_t size);

giii_err_t giii_backup_create(const giii_fs_t *fs, const char *package, const char *publisher,
                              const char *out_path, giii_backup_info_t *info);
/* Verifies a backup and lists its entries without changing anything (for the UI). */
giii_err_t giii_backup_inspect(const giii_fs_t *fs, const char *path, giii_backup_info_t *info,
                               giii_backup_entry_fn fn, void *ctx);
giii_err_t giii_backup_restore(const giii_fs_t *fs, const char *path, const char *package,
                               const char *publisher, giii_restore_policy_t policy,
                               giii_backup_info_t *info);
/* Finishes or rolls back an interrupted restore swap for every app. */
giii_err_t giii_backup_reconcile(const giii_fs_t *fs);

#ifdef __cplusplus
}
#endif
