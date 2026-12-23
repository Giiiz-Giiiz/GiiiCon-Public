/*
 * In-memory filesystem for tests, with fault injection that models a power
 * cut: after `fail_after_ops` operations the "device" stops (the failing write
 * may be half-applied), and on power-up data that was never synced is lost.
 */
#pragma once

#include "giii/storage/fs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_MEMFS_MAX_FILES 64
#define GIII_MEMFS_MAX_DIRS 32
#define GIII_MEMFS_PATH_MAX 128
#define GIII_MEMFS_MAX_FDS 8

typedef struct {
    bool used;
    char path[GIII_MEMFS_PATH_MAX];
    uint8_t *data;
    size_t len;
    size_t cap;
    uint8_t *synced;
    size_t synced_len;
    bool ever_synced;
} giii_memfs_file_t;

typedef struct {
    bool used;
    int file;
    size_t pos;
    uint32_t flags;
} giii_memfs_fd_t;

typedef struct {
    giii_memfs_file_t files[GIII_MEMFS_MAX_FILES];
    char dirs[GIII_MEMFS_MAX_DIRS][GIII_MEMFS_PATH_MAX];
    giii_memfs_fd_t fds[GIII_MEMFS_MAX_FDS];
    uint64_t capacity_bytes;
    /* fault injection */
    long ops;            /* operations executed so far */
    long fail_after_ops; /* < 0: never; op number that fails */
    bool crashed;        /* device is "off" until power_cycle */
    bool io_error_only;  /* fail one op with IO but keep running */
    bool lose_unsynced;  /* on power cycle, revert to last synced contents */
} giii_memfs_t;

void giii_memfs_init(giii_memfs_t *m, giii_fs_t *fs, uint64_t capacity_bytes);
void giii_memfs_free(giii_memfs_t *m);
/* Ends a simulated outage: drops unsynced data (if configured) and open fds. */
void giii_memfs_power_cycle(giii_memfs_t *m);
/* Flips one bit of a stored file (media corruption). */
giii_err_t giii_memfs_corrupt(giii_memfs_t *m, const char *path, size_t offset);

#ifdef __cplusplus
}
#endif
