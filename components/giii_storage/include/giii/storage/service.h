/*
 * Storage service ("giii.storage"): per-app file handles, quotas, saves and
 * mount state on top of a giii_fs_t (#7).
 *
 * Apps address files as (area, relative path). Private data and cache are
 * read-write and confined to the app's package directory; installed packages
 * are read-only; shared media is reachable only through handles the OS grants
 * (file picker / share intent, #22). When the card is removed every open
 * handle becomes GIII_ERR_UNAVAILABLE and apps get GIII_EVT_STORAGE_CHANGED.
 */
#pragma once

#include "giii/core/supervisor.h"
#include "giii/storage/fs.h"
#include "giii/storage/save.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_STORAGE_MAX_FILES 16

typedef struct {
    bool used;
    bool writable;
    bool shared_media;
    giii_owner_t owner;
    int fd;
    uint32_t epoch; /* mount epoch the descriptor belongs to */
    uint64_t size;  /* current size, for quota accounting */
    giii_handle_t handle;
} giii_storage_file_t;

typedef struct {
    uint64_t used;
    uint64_t quota; /* 0 = limited only by free space */
    bool known;
} giii_storage_usage_t;

typedef struct {
    giii_service_header_t hdr;
} giii_storage_ops_t;

typedef struct giii_storage {
    giii_supervisor_t *sup;
    giii_fs_t fs;
    bool mounted;
    bool readonly;
    uint32_t epoch;
    giii_storage_file_t files[GIII_STORAGE_MAX_FILES];
    giii_storage_usage_t *usage; /* indexed by owner id - 1, sup->cfg.max_apps entries */
    giii_storage_ops_t ops;
    uint64_t default_quota;
} giii_storage_t;

typedef struct {
    uint16_t torn_removed;
    uint16_t quarantined;
    bool restore_repaired;
} giii_mount_report_t;

giii_err_t giii_storage_init(giii_storage_t *st, giii_supervisor_t *sup,
                             giii_storage_usage_t *usage, uint64_t default_quota);
/* service_name must outlive the service (e.g. "giii.storage.sd"). */
giii_err_t giii_storage_init_named(giii_storage_t *st, giii_supervisor_t *sup,
                                   giii_storage_usage_t *usage, uint64_t default_quota,
                                   const char *service_name);
/* Mounts without repairs or writes, for write-protected media. */
giii_err_t giii_storage_mount_readonly(giii_storage_t *st, const giii_fs_t *fs);
/* OS-only: call after an explicit picker/share decision, never expose to app APIs.
 * Grants only this file; its path is not returned to the app. */
giii_err_t giii_storage_grant_media(giii_storage_t *st, giii_owner_t owner, const char *rel,
                                    uint32_t flags, giii_handle_t *out);
/* Mounts `fs`, creates the area directories and repairs interrupted operations. */
giii_err_t giii_storage_mount(giii_storage_t *st, const giii_fs_t *fs, giii_mount_report_t *rep);
/* Card removed or USB export: invalidates every open handle and notifies apps. */
void giii_storage_unmount(giii_storage_t *st);

giii_err_t giii_storage_open(giii_storage_t *st, giii_owner_t owner, giii_area_t area,
                             const char *rel, uint32_t flags, giii_handle_t *out);
long giii_storage_read(giii_storage_t *st, giii_owner_t owner, giii_handle_t h, void *buf,
                       size_t len);
long giii_storage_write(giii_storage_t *st, giii_owner_t owner, giii_handle_t h, const void *buf,
                        size_t len);
giii_err_t giii_storage_close(giii_storage_t *st, giii_owner_t owner, giii_handle_t h);
giii_err_t giii_storage_remove(giii_storage_t *st, giii_owner_t owner, giii_area_t area,
                               const char *rel);

giii_err_t giii_storage_set_quota(giii_storage_t *st, giii_owner_t owner, uint64_t quota);
giii_err_t giii_storage_usage(giii_storage_t *st, giii_owner_t owner, uint64_t *used,
                              uint64_t *quota, uint64_t *free_bytes);
/* Save slots of an app live in /data/<package>/.saves. */
giii_err_t giii_storage_saves(giii_storage_t *st, giii_owner_t owner, giii_saves_t *out);

#ifdef __cplusplus
}
#endif
