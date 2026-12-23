#include "giii/storage/backup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC "GBK1"
#define MAX_ENTRY 65536u

typedef struct {
    const giii_fs_t *fs;
    int fd;
    uint32_t crc;
    giii_err_t err;
} writer_t;

static void w_bytes(writer_t *w, const void *p, size_t n)
{
    if (w->err != GIII_OK) {
        return;
    }
    w->err = giii_fs_write_all(w->fs, w->fd, p, n);
    w->crc = giii_crc32(w->crc, p, n);
}

static void w_u16(writer_t *w, uint16_t v)
{
    uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    w_bytes(w, b, 2);
}

static void w_u32(writer_t *w, uint32_t v)
{
    uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    w_bytes(w, b, 4);
}

static void w_str(writer_t *w, const char *s)
{
    uint16_t n = (uint16_t)strlen(s);
    w_u16(w, n);
    w_bytes(w, s, n);
}

typedef struct {
    writer_t *w;
    const giii_fs_t *fs;
    char base[GIII_PATH_MAX];
    char prefix[GIII_PATH_MAX]; /* relative directory being walked */
    uint32_t entries;
    uint64_t bytes;
    bool count_only;
    giii_err_t err;
} walk_t;

static giii_err_t walk_dir(walk_t *wk);

static int walk_cb(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    walk_t *wk = ctx;
    char rel[GIII_PATH_MAX];
    int n = wk->prefix[0] ? snprintf(rel, sizeof(rel), "%s/%s", wk->prefix, name)
                          : snprintf(rel, sizeof(rel), "%s", name);
    if (n < 0 || (size_t)n >= sizeof(rel)) {
        wk->err = GIII_ERR_OVERFLOW;
        return 1;
    }
    if (is_dir) {
        char saved[GIII_PATH_MAX];
        memcpy(saved, wk->prefix, sizeof(saved));
        memcpy(wk->prefix, rel, sizeof(rel));
        giii_err_t err = walk_dir(wk);
        memcpy(wk->prefix, saved, sizeof(saved));
        if (err != GIII_OK) {
            wk->err = err;
            return 1;
        }
        return 0;
    }
    if (size > MAX_ENTRY) {
        wk->err = GIII_ERR_OVERFLOW;
        return 1;
    }
    wk->entries++;
    wk->bytes += size;
    if (wk->count_only) {
        return 0;
    }
    char full[GIII_PATH_MAX * 2];
    (void)snprintf(full, sizeof(full), "%s/%s", wk->base, rel);
    uint8_t *buf = malloc(size ? (size_t)size : 1);
    if (buf == NULL) {
        wk->err = GIII_ERR_NO_MEM;
        return 1;
    }
    int fd = wk->fs->open(wk->fs->ctx, full, GIII_FS_READ);
    giii_err_t err = fd < 0 ? (giii_err_t)fd : giii_fs_read_all(wk->fs, fd, buf, (size_t)size);
    if (fd >= 0) {
        wk->fs->close(wk->fs->ctx, fd);
    }
    if (err == GIII_OK) {
        w_str(wk->w, rel);
        w_u32(wk->w, (uint32_t)size);
        w_u32(wk->w, giii_crc32(0, buf, (size_t)size));
        w_bytes(wk->w, buf, (size_t)size);
        err = wk->w->err;
    }
    free(buf);
    if (err != GIII_OK) {
        wk->err = err;
        return 1;
    }
    return 0;
}

static giii_err_t walk_dir(walk_t *wk)
{
    char dir[GIII_PATH_MAX * 2];
    if (wk->prefix[0]) {
        (void)snprintf(dir, sizeof(dir), "%s/%s", wk->base, wk->prefix);
    } else {
        (void)snprintf(dir, sizeof(dir), "%s", wk->base);
    }
    giii_err_t err = wk->fs->list(wk->fs->ctx, dir, walk_cb, wk);
    return err != GIII_OK ? err : wk->err;
}

giii_err_t giii_backup_create(const giii_fs_t *fs, const char *package, const char *publisher,
                              const char *out_path, giii_backup_info_t *info)
{
    char base[GIII_PATH_MAX];
    giii_err_t err = giii_path_build(GIII_AREA_DATA, package, NULL, base, sizeof(base));
    if (err != GIII_OK || publisher == NULL || strlen(publisher) > 64) {
        return err != GIII_OK ? err : GIII_ERR_INVALID_ARG;
    }
    walk_t count = {.fs = fs, .count_only = true};
    memcpy(count.base, base, sizeof(base));
    giii_fs_stat_t st;
    if (fs->stat(fs->ctx, base, &st) == GIII_OK) {
        err = walk_dir(&count);
        if (err != GIII_OK) {
            return err;
        }
    }
    char part[GIII_PATH_MAX + 8];
    if (snprintf(part, sizeof(part), "%s.part", out_path) >= (int)sizeof(part)) {
        return GIII_ERR_OVERFLOW;
    }
    int fd = fs->open(fs->ctx, part, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
    if (fd < 0) {
        return (giii_err_t)fd;
    }
    writer_t w = {.fs = fs, .fd = fd, .crc = 0, .err = GIII_OK};
    w_bytes(&w, MAGIC, 4);
    w_u16(&w, 1);
    w_str(&w, publisher);
    w_str(&w, package);
    w_u32(&w, count.entries);
    walk_t wk = {.w = &w, .fs = fs};
    memcpy(wk.base, base, sizeof(base));
    if (count.entries > 0) {
        err = walk_dir(&wk);
    }
    if (err == GIII_OK) {
        uint32_t crc = w.crc;
        uint8_t b[4] = {(uint8_t)crc, (uint8_t)(crc >> 8), (uint8_t)(crc >> 16),
                        (uint8_t)(crc >> 24)};
        err = w.err != GIII_OK ? w.err : giii_fs_write_all(fs, fd, b, 4);
    }
    if (err == GIII_OK) {
        err = fs->sync(fs->ctx, fd);
    }
    fs->close(fs->ctx, fd);
    if (err == GIII_OK) {
        err = fs->rename(fs->ctx, part, out_path);
    }
    if (err != GIII_OK) {
        fs->unlink(fs->ctx, part);
        return err;
    }
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
        (void)snprintf(info->package, sizeof(info->package), "%s", package);
        (void)snprintf(info->publisher, sizeof(info->publisher), "%s", publisher);
        info->entries = wk.entries;
        info->bytes = wk.bytes;
    }
    return GIII_OK;
}

/* Bounded parser over an in-memory backup image. */
typedef struct {
    const uint8_t *p;
    size_t len;
    size_t off;
    bool bad;
} reader_t;

static const uint8_t *r_bytes(reader_t *r, size_t n)
{
    if (r->bad || n > r->len - r->off) {
        r->bad = true;
        return NULL;
    }
    const uint8_t *p = r->p + r->off;
    r->off += n;
    return p;
}

static uint32_t r_u32(reader_t *r)
{
    const uint8_t *b = r_bytes(r, 4);
    return b ? (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
                   ((uint32_t)b[3] << 24)
             : 0;
}

static uint16_t r_u16(reader_t *r)
{
    const uint8_t *b = r_bytes(r, 2);
    return b ? (uint16_t)(b[0] | (b[1] << 8)) : 0;
}

static bool r_str(reader_t *r, char *out, size_t cap)
{
    uint16_t n = r_u16(r);
    const uint8_t *b = r_bytes(r, n);
    if (b == NULL || n >= cap) {
        r->bad = true;
        return false;
    }
    memcpy(out, b, n);
    out[n] = '\0';
    return true;
}

typedef void (*entry_fn)(void *ctx, const char *rel, const uint8_t *data, uint32_t size);

static giii_err_t parse(const uint8_t *img, size_t len, giii_backup_info_t *info, entry_fn fn,
                        void *ctx)
{
    if (len < 4 + 2 + 4 + 4) {
        return GIII_ERR_CORRUPT;
    }
    uint32_t want = (uint32_t)img[len - 4] | ((uint32_t)img[len - 3] << 8) |
                    ((uint32_t)img[len - 2] << 16) | ((uint32_t)img[len - 1] << 24);
    if (giii_crc32(0, img, len - 4) != want) {
        return GIII_ERR_CORRUPT;
    }
    reader_t r = {.p = img, .len = len - 4};
    const uint8_t *magic = r_bytes(&r, 4);
    if (magic == NULL || memcmp(magic, MAGIC, 4) != 0 || r_u16(&r) != 1) {
        return GIII_ERR_CORRUPT;
    }
    memset(info, 0, sizeof(*info));
    if (!r_str(&r, info->publisher, sizeof(info->publisher)) ||
        !r_str(&r, info->package, sizeof(info->package))) {
        return GIII_ERR_CORRUPT;
    }
    uint32_t n = r_u32(&r);
    for (uint32_t i = 0; i < n && !r.bad; i++) {
        char rel[GIII_PATH_MAX];
        if (!r_str(&r, rel, sizeof(rel))) {
            break;
        }
        uint32_t size = r_u32(&r);
        uint32_t crc = r_u32(&r);
        const uint8_t *data = r_bytes(&r, size);
        if (data == NULL || giii_crc32(0, data, size) != crc ||
            giii_path_check_relative(rel) != GIII_OK) {
            return GIII_ERR_CORRUPT; /* also rejects "../" smuggled into a backup */
        }
        info->entries++;
        info->bytes += size;
        if (fn != NULL) {
            fn(ctx, rel, data, size);
        }
    }
    if (r.bad || r.off != r.len || info->entries != n ||
        giii_path_check_package_id(info->package) != GIII_OK) {
        return GIII_ERR_CORRUPT;
    }
    return GIII_OK;
}

static giii_err_t load(const giii_fs_t *fs, const char *path, uint8_t **img, size_t *len)
{
    giii_fs_stat_t st;
    giii_err_t err = fs->stat(fs->ctx, path, &st);
    if (err != GIII_OK) {
        return err;
    }
    if (st.is_dir || st.size > 16ull * 1024u * 1024u) {
        return GIII_ERR_OVERFLOW;
    }
    *img = malloc(st.size ? (size_t)st.size : 1);
    if (*img == NULL) {
        return GIII_ERR_NO_MEM;
    }
    int fd = fs->open(fs->ctx, path, GIII_FS_READ);
    err = fd < 0 ? (giii_err_t)fd : giii_fs_read_all(fs, fd, *img, (size_t)st.size);
    if (fd >= 0) {
        fs->close(fs->ctx, fd);
    }
    if (err != GIII_OK) {
        free(*img);
        *img = NULL;
        return err;
    }
    *len = (size_t)st.size;
    return GIII_OK;
}

typedef struct {
    giii_backup_entry_fn fn;
    void *ctx;
} inspect_ctx_t;

static void inspect_cb(void *ctx, const char *rel, const uint8_t *data, uint32_t size)
{
    (void)data;
    inspect_ctx_t *ic = ctx;
    if (ic->fn != NULL) {
        ic->fn(ic->ctx, rel, size);
    }
}

giii_err_t giii_backup_inspect(const giii_fs_t *fs, const char *path, giii_backup_info_t *info,
                               giii_backup_entry_fn fn, void *ctx)
{
    uint8_t *img = NULL;
    size_t len = 0;
    giii_err_t err = load(fs, path, &img, &len);
    if (err != GIII_OK) {
        return err;
    }
    inspect_ctx_t ic = {.fn = fn, .ctx = ctx};
    err = parse(img, len, info, inspect_cb, &ic);
    free(img);
    return err;
}

typedef struct {
    const giii_fs_t *fs;
    char base[GIII_PATH_MAX];
    giii_err_t err;
} restore_ctx_t;

static void restore_cb(void *ctx, const char *rel, const uint8_t *data, uint32_t size)
{
    restore_ctx_t *rc = ctx;
    if (rc->err != GIII_OK) {
        return;
    }
    char full[GIII_PATH_MAX * 2];
    (void)snprintf(full, sizeof(full), "%s/%s", rc->base, rel);
    char dir[GIII_PATH_MAX * 2];
    memcpy(dir, full, sizeof(dir));
    char *slash = strrchr(dir, '/');
    if (slash != NULL) {
        *slash = '\0';
        rc->err = giii_fs_mkdirs(rc->fs, dir);
        if (rc->err != GIII_OK) {
            return;
        }
    }
    int fd = rc->fs->open(rc->fs->ctx, full, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
    if (fd < 0) {
        rc->err = (giii_err_t)fd;
        return;
    }
    rc->err = giii_fs_write_all(rc->fs, fd, data, size);
    if (rc->err == GIII_OK) {
        rc->err = rc->fs->sync(rc->fs->ctx, fd);
    }
    rc->fs->close(rc->fs->ctx, fd);
}

static bool exists(const giii_fs_t *fs, const char *path)
{
    giii_fs_stat_t st;
    return fs->stat(fs->ctx, path, &st) == GIII_OK;
}

giii_err_t giii_backup_restore(const giii_fs_t *fs, const char *path, const char *package,
                               const char *publisher, giii_restore_policy_t policy,
                               giii_backup_info_t *info)
{
    uint8_t *img = NULL;
    size_t len = 0;
    giii_backup_info_t local;
    if (info == NULL) {
        info = &local;
    }
    giii_err_t err = load(fs, path, &img, &len);
    if (err != GIII_OK) {
        return err;
    }
    err = parse(img, len, info, NULL, NULL); /* full verification before any change */
    if (err == GIII_OK && strcmp(info->package, package) != 0) {
        err = GIII_ERR_INVALID_ARG;
    }
    if (err == GIII_OK && strcmp(info->publisher, publisher) != 0 &&
        policy != GIII_RESTORE_ALLOW_PUBLISHER_CHANGE) {
        err = GIII_ERR_DENIED;
    }
    restore_ctx_t rc = {.fs = fs, .err = GIII_OK};
    char data_dir[GIII_PATH_MAX], old_dir[GIII_PATH_MAX + 8];
    if (err == GIII_OK) {
        err = giii_path_build(GIII_AREA_STAGING, package, NULL, rc.base, sizeof(rc.base));
    }
    if (err == GIII_OK) {
        err = giii_path_build(GIII_AREA_DATA, package, NULL, data_dir, sizeof(data_dir));
        (void)snprintf(old_dir, sizeof(old_dir), "%s.old", data_dir);
    }
    if (err == GIII_OK) {
        if (exists(fs, rc.base)) {
            err = giii_fs_rmtree(fs, rc.base);
        }
        if (err == GIII_OK) {
            err = giii_fs_mkdirs(fs, rc.base);
        }
    }
    if (err == GIII_OK) {
        err = parse(img, len, info, restore_cb, &rc);
        if (err == GIII_OK) {
            err = rc.err;
        }
    }
    free(img);
    if (err != GIII_OK) {
        return err;
    }
    /* Swap: data -> data.old, staging -> data, drop data.old. See giii_backup_reconcile. */
    if (exists(fs, data_dir)) {
        err = fs->rename(fs->ctx, data_dir, old_dir);
        if (err != GIII_OK) {
            return err;
        }
    }
    err = giii_fs_mkdirs(fs, giii_area_dir(GIII_AREA_DATA));
    if (err == GIII_OK) {
        err = fs->rename(fs->ctx, rc.base, data_dir);
    }
    if (err != GIII_OK) {
        fs->rename(fs->ctx, old_dir, data_dir); /* undo; reconcile retries if this fails */
        return err;
    }
    if (exists(fs, old_dir)) {
        giii_fs_rmtree(fs, old_dir);
    }
    return GIII_OK;
}

typedef struct {
    const giii_fs_t *fs;
    giii_err_t err;
} rec_ctx_t;

static int rec_cb(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    (void)size;
    rec_ctx_t *rc = ctx;
    size_t n = strlen(name);
    if (!is_dir || n < 5 || n > 100 || strcmp(name + n - 4, ".old") != 0) {
        return 0;
    }
    char old[GIII_PATH_MAX], cur[GIII_PATH_MAX];
    if (snprintf(old, sizeof(old), "/data/%s", name) >= (int)sizeof(old) ||
        snprintf(cur, sizeof(cur), "/data/%.*s", (int)(n - 4), name) >= (int)sizeof(cur)) {
        return 0;
    }
    giii_err_t err = exists(rc->fs, cur) ? giii_fs_rmtree(rc->fs, old) /* swap finished */
                                         : rc->fs->rename(rc->fs->ctx, old, cur); /* roll back */
    if (err != GIII_OK) {
        rc->err = err;
    }
    return 0;
}

giii_err_t giii_backup_reconcile(const giii_fs_t *fs)
{
    rec_ctx_t rc = {.fs = fs, .err = GIII_OK};
    if (exists(fs, "/data")) {
        giii_err_t err = fs->list(fs->ctx, "/data", rec_cb, &rc);
        if (err != GIII_OK) {
            return err;
        }
    }
    if (exists(fs, "/staging")) {
        giii_err_t err = giii_fs_rmtree(fs, "/staging");
        if (err != GIII_OK) {
            return err;
        }
    }
    return rc.err;
}
