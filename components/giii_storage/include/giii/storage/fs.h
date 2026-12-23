/*
 * Minimal filesystem operations used by the storage service. Backends:
 * POSIX (ESP-IDF FATFS VFS on the device, the host filesystem in tools/tests)
 * and an in-memory filesystem with power-loss / I/O fault injection.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    GIII_FS_READ = 1u << 0,
    GIII_FS_WRITE = 1u << 1,
    GIII_FS_CREATE = 1u << 2,
    GIII_FS_TRUNCATE = 1u << 3,
    GIII_FS_EXCLUSIVE = 1u << 4,
    GIII_FS_APPEND = 1u << 5,
};

typedef struct {
    uint64_t size;
    bool is_dir;
} giii_fs_stat_t;

/* Return non-zero to stop the listing. */
typedef int (*giii_fs_list_fn)(void *ctx, const char *name, bool is_dir, uint64_t size);

typedef struct giii_fs {
    void *ctx;
    /* >= 0: descriptor; < 0: giii_err_t */
    int (*open)(void *ctx, const char *path, uint32_t flags);
    /* >= 0: bytes; < 0: giii_err_t */
    long (*read)(void *ctx, int fd, void *buf, size_t len);
    long (*write)(void *ctx, int fd, const void *buf, size_t len);
    giii_err_t (*seek)(void *ctx, int fd, uint64_t offset);
    giii_err_t (*sync)(void *ctx, int fd);
    giii_err_t (*close)(void *ctx, int fd);
    giii_err_t (*rename)(void *ctx, const char *from, const char *to);
    giii_err_t (*unlink)(void *ctx, const char *path);
    giii_err_t (*mkdir)(void *ctx, const char *path);
    giii_err_t (*rmdir)(void *ctx, const char *path);
    giii_err_t (*stat)(void *ctx, const char *path, giii_fs_stat_t *out);
    giii_err_t (*list)(void *ctx, const char *dir, giii_fs_list_fn fn, void *fn_ctx);
    giii_err_t (*space)(void *ctx, uint64_t *free_bytes, uint64_t *total_bytes);
} giii_fs_t;

/* POSIX backend rooted at `root` (e.g. "/sdcard"). `root` must outlive the fs. */
void giii_fs_posix_init(giii_fs_t *fs, const char *root);

/* Convenience helpers built on the ops table. */
giii_err_t giii_fs_write_all(const giii_fs_t *fs, int fd, const void *buf, size_t len);
giii_err_t giii_fs_read_all(const giii_fs_t *fs, int fd, void *buf, size_t len);
giii_err_t giii_fs_mkdirs(const giii_fs_t *fs, const char *path);
/* Recursively sums file sizes under `dir`. */
giii_err_t giii_fs_du(const giii_fs_t *fs, const char *dir, uint64_t *bytes);
giii_err_t giii_fs_rmtree(const giii_fs_t *fs, const char *dir);

uint32_t giii_crc32(uint32_t crc, const void *data, size_t len);

#ifdef __cplusplus
}
#endif
