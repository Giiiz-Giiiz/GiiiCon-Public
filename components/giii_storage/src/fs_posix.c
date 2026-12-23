/* POSIX backend: ESP-IDF FATFS VFS on the device, the host filesystem in tests. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "giii/storage/fs.h"

#if !defined(ESP_PLATFORM)
#include <sys/statvfs.h>
#else
#include "esp_vfs_fat.h"
#endif

typedef struct {
    const char *root;
} posix_ctx_t;

static posix_ctx_t s_ctx_pool[4];

static giii_err_t from_errno(int e)
{
    switch (e) {
    case ENOENT:
    case ENOTDIR:
        return GIII_ERR_NOT_FOUND;
    case EEXIST:
    case ENOTEMPTY:
        return GIII_ERR_EXISTS;
    case ENOSPC:
        return GIII_ERR_NO_SPACE;
    case ENOMEM:
        return GIII_ERR_NO_MEM;
    case EACCES:
    case EPERM:
    case EROFS:
        return GIII_ERR_DENIED;
    case EBUSY:
        return GIII_ERR_BUSY;
    case EINVAL:
    case ENAMETOOLONG:
        return GIII_ERR_INVALID_ARG;
    default:
        return GIII_ERR_IO;
    }
}

static int full(const posix_ctx_t *c, const char *path, char *out, size_t cap)
{
    int n = snprintf(out, cap, "%s%s", c->root, path);
    return (n < 0 || (size_t)n >= cap) ? -1 : 0;
}

#define FULL(var, path)                                                                            \
    char var[256];                                                                                 \
    if (full(ctx, (path), var, sizeof(var)) != 0) {                                                \
        return GIII_ERR_OVERFLOW;                                                                  \
    }

static int p_open(void *ctx, const char *path, uint32_t flags)
{
    FULL(p, path);
    int oflags = 0;
    if ((flags & GIII_FS_READ) && (flags & GIII_FS_WRITE)) {
        oflags = O_RDWR;
    } else if (flags & GIII_FS_WRITE) {
        oflags = O_WRONLY;
    } else {
        oflags = O_RDONLY;
    }
    if (flags & GIII_FS_CREATE) {
        oflags |= O_CREAT;
    }
    if (flags & GIII_FS_TRUNCATE) {
        oflags |= O_TRUNC;
    }
    if (flags & GIII_FS_EXCLUSIVE) {
        oflags |= O_EXCL;
    }
    if (flags & GIII_FS_APPEND) {
        oflags |= O_APPEND;
    }
    int fd = open(p, oflags, 0644);
    return fd >= 0 ? fd : (int)from_errno(errno);
}

static long p_read(void *ctx, int fd, void *buf, size_t len)
{
    (void)ctx;
    ssize_t n = read(fd, buf, len);
    return n >= 0 ? (long)n : (long)from_errno(errno);
}

static long p_write(void *ctx, int fd, const void *buf, size_t len)
{
    (void)ctx;
    ssize_t n = write(fd, buf, len);
    return n >= 0 ? (long)n : (long)from_errno(errno);
}

static giii_err_t p_seek(void *ctx, int fd, uint64_t offset)
{
    (void)ctx;
    return lseek(fd, (off_t)offset, SEEK_SET) >= 0 ? GIII_OK : from_errno(errno);
}

static giii_err_t p_sync(void *ctx, int fd)
{
    (void)ctx;
    return fsync(fd) == 0 ? GIII_OK : from_errno(errno);
}

static giii_err_t p_close(void *ctx, int fd)
{
    (void)ctx;
    return close(fd) == 0 ? GIII_OK : from_errno(errno);
}

static giii_err_t p_rename(void *ctx, const char *from, const char *to)
{
    FULL(a, from);
    FULL(b, to);
    /* FAT rename does not replace an existing target. */
    struct stat st;
    if (stat(b, &st) == 0 && !S_ISDIR(st.st_mode)) {
        unlink(b);
    }
    return rename(a, b) == 0 ? GIII_OK : from_errno(errno);
}

static giii_err_t p_unlink(void *ctx, const char *path)
{
    FULL(p, path);
    return unlink(p) == 0 ? GIII_OK : from_errno(errno);
}

static giii_err_t p_mkdir(void *ctx, const char *path)
{
    FULL(p, path);
    return mkdir(p, 0755) == 0 ? GIII_OK : from_errno(errno);
}

static giii_err_t p_rmdir(void *ctx, const char *path)
{
    FULL(p, path);
    return rmdir(p) == 0 ? GIII_OK : from_errno(errno);
}

static giii_err_t p_stat(void *ctx, const char *path, giii_fs_stat_t *out)
{
    FULL(p, path);
    struct stat st;
    if (stat(p, &st) != 0) {
        return from_errno(errno);
    }
    out->is_dir = S_ISDIR(st.st_mode);
    out->size = (uint64_t)st.st_size;
    return GIII_OK;
}

static giii_err_t p_list(void *ctx, const char *dir, giii_fs_list_fn fn, void *fn_ctx)
{
    FULL(p, dir);
    DIR *d = opendir(p);
    if (d == NULL) {
        return from_errno(errno);
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        char child[256];
        struct stat st;
        if (snprintf(child, sizeof(child), "%s/%s", p, e->d_name) >= (int)sizeof(child) ||
            stat(child, &st) != 0) {
            continue;
        }
        if (fn(fn_ctx, e->d_name, S_ISDIR(st.st_mode), (uint64_t)st.st_size) != 0) {
            break;
        }
    }
    closedir(d);
    return GIII_OK;
}

static giii_err_t p_space(void *ctx, uint64_t *free_bytes, uint64_t *total_bytes)
{
    const posix_ctx_t *c = ctx;
#if defined(ESP_PLATFORM)
    uint64_t total = 0, free_b = 0;
    if (esp_vfs_fat_info(c->root, &total, &free_b) != ESP_OK) {
        return GIII_ERR_UNAVAILABLE;
    }
    *total_bytes = total;
    *free_bytes = free_b;
#else
    struct statvfs v;
    if (statvfs(c->root[0] ? c->root : "/", &v) != 0) {
        return from_errno(errno);
    }
    *total_bytes = (uint64_t)v.f_blocks * v.f_frsize;
    *free_bytes = (uint64_t)v.f_bavail * v.f_frsize;
#endif
    return GIII_OK;
}

void giii_fs_posix_init(giii_fs_t *fs, const char *root)
{
    posix_ctx_t *c = NULL;
    for (size_t i = 0; i < sizeof(s_ctx_pool) / sizeof(s_ctx_pool[0]); i++) {
        if (s_ctx_pool[i].root == NULL || strcmp(s_ctx_pool[i].root, root) == 0) {
            c = &s_ctx_pool[i];
            break;
        }
    }
    if (c == NULL) {
        c = &s_ctx_pool[0];
    }
    c->root = root;
    *fs = (giii_fs_t){
        .ctx = c,
        .open = p_open,
        .read = p_read,
        .write = p_write,
        .seek = p_seek,
        .sync = p_sync,
        .close = p_close,
        .rename = p_rename,
        .unlink = p_unlink,
        .mkdir = p_mkdir,
        .rmdir = p_rmdir,
        .stat = p_stat,
        .list = p_list,
        .space = p_space,
    };
}
