#include <stdio.h>
#include <string.h>

#include "giii/storage/fs.h"

giii_err_t giii_fs_write_all(const giii_fs_t *fs, int fd, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len > 0) {
        long n = fs->write(fs->ctx, fd, p, len);
        if (n < 0) {
            return (giii_err_t)n;
        }
        if (n == 0) {
            return GIII_ERR_NO_SPACE;
        }
        p += n;
        len -= (size_t)n;
    }
    return GIII_OK;
}

giii_err_t giii_fs_read_all(const giii_fs_t *fs, int fd, void *buf, size_t len)
{
    uint8_t *p = buf;
    while (len > 0) {
        long n = fs->read(fs->ctx, fd, p, len);
        if (n < 0) {
            return (giii_err_t)n;
        }
        if (n == 0) {
            return GIII_ERR_CORRUPT; /* shorter than expected */
        }
        p += n;
        len -= (size_t)n;
    }
    return GIII_OK;
}

giii_err_t giii_fs_mkdirs(const giii_fs_t *fs, const char *path)
{
    char buf[256];
    size_t n = strlen(path);
    if (n >= sizeof(buf)) {
        return GIII_ERR_OVERFLOW;
    }
    memcpy(buf, path, n + 1);
    for (size_t i = 1; i <= n; i++) {
        if (buf[i] == '/' || buf[i] == '\0') {
            char c = buf[i];
            buf[i] = '\0';
            giii_fs_stat_t st;
            if (fs->stat(fs->ctx, buf, &st) != GIII_OK) {
                giii_err_t err = fs->mkdir(fs->ctx, buf);
                if (err != GIII_OK && err != GIII_ERR_EXISTS) {
                    return err;
                }
            } else if (!st.is_dir) {
                return GIII_ERR_EXISTS;
            }
            buf[i] = c;
        }
    }
    return GIII_OK;
}

typedef struct {
    const giii_fs_t *fs;
    const char *dir;
    uint64_t total;
    giii_err_t err;
    bool remove;
} walk_t;

static giii_err_t walk(const giii_fs_t *fs, const char *dir, uint64_t *total, bool remove);

static int walk_cb(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    walk_t *w = ctx;
    char path[256];
    if (snprintf(path, sizeof(path), "%s/%s", w->dir, name) >= (int)sizeof(path)) {
        w->err = GIII_ERR_OVERFLOW;
        return 1;
    }
    if (is_dir) {
        giii_err_t err = walk(w->fs, path, &w->total, w->remove);
        if (err != GIII_OK) {
            w->err = err;
            return 1;
        }
    } else {
        w->total += size;
        if (w->remove) {
            giii_err_t err = w->fs->unlink(w->fs->ctx, path);
            if (err != GIII_OK) {
                w->err = err;
                return 1;
            }
        }
    }
    return 0;
}

static giii_err_t walk(const giii_fs_t *fs, const char *dir, uint64_t *total, bool remove)
{
    walk_t w = {.fs = fs, .dir = dir, .total = 0, .err = GIII_OK, .remove = remove};
    giii_err_t err = fs->list(fs->ctx, dir, walk_cb, &w);
    if (err != GIII_OK) {
        return err;
    }
    if (w.err != GIII_OK) {
        return w.err;
    }
    *total += w.total;
    if (remove) {
        return fs->rmdir(fs->ctx, dir);
    }
    return GIII_OK;
}

giii_err_t giii_fs_du(const giii_fs_t *fs, const char *dir, uint64_t *bytes)
{
    *bytes = 0;
    return walk(fs, dir, bytes, false);
}

giii_err_t giii_fs_rmtree(const giii_fs_t *fs, const char *dir)
{
    uint64_t ignored = 0;
    return walk(fs, dir, &ignored, true);
}
