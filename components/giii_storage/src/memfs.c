#include "giii/storage/memfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Every mutating operation passes through here so a power cut can be injected. */
static giii_err_t tick(giii_memfs_t *m)
{
    if (m->crashed) {
        return GIII_ERR_IO;
    }
    long op = m->ops++;
    if (m->fail_after_ops >= 0 && op == m->fail_after_ops) {
        if (m->io_error_only) {
            m->fail_after_ops = -1;
        } else {
            m->crashed = true;
        }
        return GIII_ERR_IO;
    }
    return GIII_OK;
}

static int find_file(const giii_memfs_t *m, const char *path)
{
    for (int i = 0; i < GIII_MEMFS_MAX_FILES; i++) {
        if (m->files[i].used && strcmp(m->files[i].path, path) == 0) {
            return i;
        }
    }
    return -1;
}

static int find_dir(const giii_memfs_t *m, const char *path)
{
    for (int i = 0; i < GIII_MEMFS_MAX_DIRS; i++) {
        if (m->dirs[i][0] != '\0' && strcmp(m->dirs[i], path) == 0) {
            return i;
        }
    }
    return -1;
}

static bool is_dir(const giii_memfs_t *m, const char *path)
{
    return strcmp(path, "/") == 0 || find_dir(m, path) >= 0;
}

/* Copies the parent directory of `path` into `out`. */
static void parent_of(const char *path, char *out, size_t cap)
{
    (void)snprintf(out, cap, "%s", path);
    char *slash = strrchr(out, '/');
    if (slash == NULL || slash == out) {
        (void)snprintf(out, cap, "/");
    } else {
        *slash = '\0';
    }
}

static bool parent_exists(const giii_memfs_t *m, const char *path)
{
    char parent[GIII_MEMFS_PATH_MAX];
    parent_of(path, parent, sizeof(parent));
    return is_dir(m, parent);
}

static uint64_t used_bytes(const giii_memfs_t *m)
{
    uint64_t n = 0;
    for (int i = 0; i < GIII_MEMFS_MAX_FILES; i++) {
        if (m->files[i].used) {
            n += m->files[i].len;
        }
    }
    return n;
}

static int m_open(void *ctx, const char *path, uint32_t flags)
{
    giii_memfs_t *m = ctx;
    if (strlen(path) >= GIII_MEMFS_PATH_MAX || path[0] != '/') {
        return GIII_ERR_INVALID_ARG;
    }
    if (m->crashed) {
        return GIII_ERR_IO;
    }
    int f = find_file(m, path);
    if (f >= 0 && (flags & GIII_FS_EXCLUSIVE)) {
        return GIII_ERR_EXISTS;
    }
    if (f < 0 && is_dir(m, path)) {
        return GIII_ERR_INVALID_ARG;
    }
    if (f < 0) {
        if (!(flags & GIII_FS_CREATE)) {
            return GIII_ERR_NOT_FOUND;
        }
        if (!parent_exists(m, path)) {
            return GIII_ERR_NOT_FOUND;
        }
        giii_err_t err = tick(m);
        if (err != GIII_OK) {
            return err;
        }
        for (int i = 0; i < GIII_MEMFS_MAX_FILES && f < 0; i++) {
            if (!m->files[i].used) {
                f = i;
            }
        }
        if (f < 0) {
            return GIII_ERR_NO_SPACE;
        }
        memset(&m->files[f], 0, sizeof(m->files[f]));
        m->files[f].used = true;
        (void)snprintf(m->files[f].path, GIII_MEMFS_PATH_MAX, "%s", path);
    } else if (flags & GIII_FS_TRUNCATE) {
        giii_err_t err = tick(m);
        if (err != GIII_OK) {
            return err;
        }
        m->files[f].len = 0;
    }
    for (int i = 0; i < GIII_MEMFS_MAX_FDS; i++) {
        if (!m->fds[i].used) {
            m->fds[i].used = true;
            m->fds[i].file = f;
            m->fds[i].flags = flags;
            m->fds[i].pos = (flags & GIII_FS_APPEND) ? m->files[f].len : 0;
            return i;
        }
    }
    return GIII_ERR_NO_MEM;
}

static giii_memfs_fd_t *fd_of(giii_memfs_t *m, int fd)
{
    if (fd < 0 || fd >= GIII_MEMFS_MAX_FDS || !m->fds[fd].used) {
        return NULL;
    }
    return &m->fds[fd];
}

static long m_read(void *ctx, int fd, void *buf, size_t len)
{
    giii_memfs_t *m = ctx;
    giii_memfs_fd_t *d = fd_of(m, fd);
    if (d == NULL || m->crashed) {
        return d == NULL ? GIII_ERR_INVALID_ARG : GIII_ERR_IO;
    }
    giii_memfs_file_t *f = &m->files[d->file];
    if (d->pos >= f->len) {
        return 0;
    }
    size_t n = f->len - d->pos < len ? f->len - d->pos : len;
    memcpy(buf, f->data + d->pos, n);
    d->pos += n;
    return (long)n;
}

static bool reserve(giii_memfs_file_t *f, size_t need)
{
    if (need <= f->cap) {
        return true;
    }
    size_t cap = f->cap ? f->cap : 64;
    while (cap < need) {
        cap *= 2;
    }
    uint8_t *p = realloc(f->data, cap);
    if (p == NULL) {
        return false;
    }
    f->data = p;
    f->cap = cap;
    return true;
}

static long m_write(void *ctx, int fd, const void *buf, size_t len)
{
    giii_memfs_t *m = ctx;
    giii_memfs_fd_t *d = fd_of(m, fd);
    if (d == NULL || !(d->flags & GIII_FS_WRITE)) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_memfs_file_t *f = &m->files[d->file];
    size_t end = d->pos + len;
    if (end > f->len && used_bytes(m) + (end - f->len) > m->capacity_bytes) {
        return GIII_ERR_NO_SPACE;
    }
    giii_err_t err = tick(m);
    if (err != GIII_OK && !m->crashed) {
        return err; /* transient I/O error: nothing written */
    }
    size_t n = len;
    if (err != GIII_OK) {
        n = len / 2; /* power cut in the middle of the write */
    }
    if (!reserve(f, d->pos + n)) {
        return GIII_ERR_NO_MEM;
    }
    memcpy(f->data + d->pos, buf, n);
    d->pos += n;
    if (d->pos > f->len) {
        f->len = d->pos;
    }
    return err != GIII_OK ? err : (long)n;
}

static giii_err_t m_seek(void *ctx, int fd, uint64_t offset)
{
    giii_memfs_t *m = ctx;
    giii_memfs_fd_t *d = fd_of(m, fd);
    if (d == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    d->pos = (size_t)offset;
    return GIII_OK;
}

static giii_err_t m_sync(void *ctx, int fd)
{
    giii_memfs_t *m = ctx;
    giii_memfs_fd_t *d = fd_of(m, fd);
    if (d == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_err_t err = tick(m);
    if (err != GIII_OK) {
        return err;
    }
    giii_memfs_file_t *f = &m->files[d->file];
    uint8_t *copy = malloc(f->len ? f->len : 1);
    if (copy == NULL) {
        return GIII_ERR_NO_MEM;
    }
    if (f->len) {
        memcpy(copy, f->data, f->len);
    }
    free(f->synced);
    f->synced = copy;
    f->synced_len = f->len;
    f->ever_synced = true;
    return GIII_OK;
}

static giii_err_t m_close(void *ctx, int fd)
{
    giii_memfs_t *m = ctx;
    giii_memfs_fd_t *d = fd_of(m, fd);
    if (d == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    d->used = false;
    return GIII_OK;
}

static void rename_prefix(char *path, const char *from, const char *to)
{
    char tmp[GIII_MEMFS_PATH_MAX];
    (void)snprintf(tmp, sizeof(tmp), "%s%s", to, path + strlen(from));
    (void)snprintf(path, GIII_MEMFS_PATH_MAX, "%s", tmp);
}

static bool under(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && path[n] == '/';
}

static giii_err_t m_rename(void *ctx, const char *from, const char *to)
{
    giii_memfs_t *m = ctx;
    if (!parent_exists(m, to)) {
        return GIII_ERR_NOT_FOUND;
    }
    int f = find_file(m, from);
    int d = find_dir(m, from);
    if (f < 0 && d < 0) {
        return m->crashed ? GIII_ERR_IO : GIII_ERR_NOT_FOUND;
    }
    giii_err_t err = tick(m);
    if (err != GIII_OK) {
        return err;
    }
    if (f >= 0) {
        int existing = find_file(m, to);
        if (existing >= 0) {
            free(m->files[existing].data);
            free(m->files[existing].synced);
            memset(&m->files[existing], 0, sizeof(m->files[existing]));
        }
        (void)snprintf(m->files[f].path, GIII_MEMFS_PATH_MAX, "%s", to);
        return GIII_OK;
    }
    if (is_dir(m, to)) {
        return GIII_ERR_EXISTS;
    }
    for (int i = 0; i < GIII_MEMFS_MAX_FILES; i++) {
        if (m->files[i].used && under(m->files[i].path, from)) {
            rename_prefix(m->files[i].path, from, to);
        }
    }
    for (int i = 0; i < GIII_MEMFS_MAX_DIRS; i++) {
        if (m->dirs[i][0] != '\0' && under(m->dirs[i], from)) {
            rename_prefix(m->dirs[i], from, to);
        }
    }
    (void)snprintf(m->dirs[d], GIII_MEMFS_PATH_MAX, "%s", to);
    return GIII_OK;
}

static giii_err_t m_unlink(void *ctx, const char *path)
{
    giii_memfs_t *m = ctx;
    int f = find_file(m, path);
    if (f < 0) {
        return m->crashed ? GIII_ERR_IO : GIII_ERR_NOT_FOUND;
    }
    for (int i = 0; i < GIII_MEMFS_MAX_FDS; i++) {
        if (m->fds[i].used && m->fds[i].file == f) {
            return GIII_ERR_BUSY;
        }
    }
    giii_err_t err = tick(m);
    if (err != GIII_OK) {
        return err;
    }
    free(m->files[f].data);
    free(m->files[f].synced);
    memset(&m->files[f], 0, sizeof(m->files[f]));
    return GIII_OK;
}

static giii_err_t m_mkdir(void *ctx, const char *path)
{
    giii_memfs_t *m = ctx;
    if (is_dir(m, path) || find_file(m, path) >= 0) {
        return GIII_ERR_EXISTS;
    }
    if (!parent_exists(m, path)) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_err_t err = tick(m);
    if (err != GIII_OK) {
        return err;
    }
    for (int i = 0; i < GIII_MEMFS_MAX_DIRS; i++) {
        if (m->dirs[i][0] == '\0') {
            (void)snprintf(m->dirs[i], GIII_MEMFS_PATH_MAX, "%s", path);
            return GIII_OK;
        }
    }
    return GIII_ERR_NO_SPACE;
}

static giii_err_t m_rmdir(void *ctx, const char *path)
{
    giii_memfs_t *m = ctx;
    int d = find_dir(m, path);
    if (d < 0) {
        return GIII_ERR_NOT_FOUND;
    }
    for (int i = 0; i < GIII_MEMFS_MAX_FILES; i++) {
        if (m->files[i].used && under(m->files[i].path, path)) {
            return GIII_ERR_BUSY;
        }
    }
    for (int i = 0; i < GIII_MEMFS_MAX_DIRS; i++) {
        if (m->dirs[i][0] != '\0' && under(m->dirs[i], path)) {
            return GIII_ERR_BUSY;
        }
    }
    giii_err_t err = tick(m);
    if (err != GIII_OK) {
        return err;
    }
    m->dirs[d][0] = '\0';
    return GIII_OK;
}

static giii_err_t m_stat(void *ctx, const char *path, giii_fs_stat_t *out)
{
    giii_memfs_t *m = ctx;
    if (m->crashed) {
        return GIII_ERR_IO;
    }
    if (is_dir(m, path)) {
        out->is_dir = true;
        out->size = 0;
        return GIII_OK;
    }
    int f = find_file(m, path);
    if (f < 0) {
        return GIII_ERR_NOT_FOUND;
    }
    out->is_dir = false;
    out->size = m->files[f].len;
    return GIII_OK;
}

static bool direct_child(const char *path, const char *dir, const char **name)
{
    size_t n = strcmp(dir, "/") == 0 ? 0 : strlen(dir);
    if (strncmp(path, dir, n) != 0 || path[n] != '/' || path[n + 1] == '\0') {
        return false;
    }
    if (strchr(path + n + 1, '/') != NULL) {
        return false;
    }
    *name = path + n + 1;
    return true;
}

static giii_err_t m_list(void *ctx, const char *dir, giii_fs_list_fn fn, void *fn_ctx)
{
    giii_memfs_t *m = ctx;
    if (m->crashed) {
        return GIII_ERR_IO;
    }
    if (!is_dir(m, dir)) {
        return GIII_ERR_NOT_FOUND;
    }
    /* Snapshot names first: the callback may unlink entries. */
    char names[GIII_MEMFS_MAX_FILES + GIII_MEMFS_MAX_DIRS][GIII_MEMFS_PATH_MAX];
    bool dirs[GIII_MEMFS_MAX_FILES + GIII_MEMFS_MAX_DIRS];
    uint64_t sizes[GIII_MEMFS_MAX_FILES + GIII_MEMFS_MAX_DIRS];
    int n = 0;
    const char *name;
    for (int i = 0; i < GIII_MEMFS_MAX_DIRS; i++) {
        if (m->dirs[i][0] != '\0' && direct_child(m->dirs[i], dir, &name)) {
            (void)snprintf(names[n], GIII_MEMFS_PATH_MAX, "%s", name);
            dirs[n] = true;
            sizes[n++] = 0;
        }
    }
    for (int i = 0; i < GIII_MEMFS_MAX_FILES; i++) {
        if (m->files[i].used && direct_child(m->files[i].path, dir, &name)) {
            (void)snprintf(names[n], GIII_MEMFS_PATH_MAX, "%s", name);
            dirs[n] = false;
            sizes[n++] = m->files[i].len;
        }
    }
    for (int i = 0; i < n; i++) {
        if (fn(fn_ctx, names[i], dirs[i], sizes[i]) != 0) {
            break;
        }
    }
    return GIII_OK;
}

static giii_err_t m_space(void *ctx, uint64_t *free_bytes, uint64_t *total_bytes)
{
    giii_memfs_t *m = ctx;
    uint64_t used = used_bytes(m);
    *total_bytes = m->capacity_bytes;
    *free_bytes = used < m->capacity_bytes ? m->capacity_bytes - used : 0;
    return GIII_OK;
}

void giii_memfs_init(giii_memfs_t *m, giii_fs_t *fs, uint64_t capacity_bytes)
{
    memset(m, 0, sizeof(*m));
    m->capacity_bytes = capacity_bytes;
    m->fail_after_ops = -1;
    m->lose_unsynced = true;
    *fs = (giii_fs_t){
        .ctx = m,
        .open = m_open,
        .read = m_read,
        .write = m_write,
        .seek = m_seek,
        .sync = m_sync,
        .close = m_close,
        .rename = m_rename,
        .unlink = m_unlink,
        .mkdir = m_mkdir,
        .rmdir = m_rmdir,
        .stat = m_stat,
        .list = m_list,
        .space = m_space,
    };
}

void giii_memfs_free(giii_memfs_t *m)
{
    for (int i = 0; i < GIII_MEMFS_MAX_FILES; i++) {
        free(m->files[i].data);
        free(m->files[i].synced);
    }
    memset(m->files, 0, sizeof(m->files));
}

void giii_memfs_power_cycle(giii_memfs_t *m)
{
    memset(m->fds, 0, sizeof(m->fds));
    m->crashed = false;
    m->fail_after_ops = -1;
    if (!m->lose_unsynced) {
        return;
    }
    for (int i = 0; i < GIII_MEMFS_MAX_FILES; i++) {
        giii_memfs_file_t *f = &m->files[i];
        if (!f->used) {
            continue;
        }
        if (!f->ever_synced) {
            /* FAT allocates the entry but the data never reached the card. */
            f->len = 0;
            continue;
        }
        if (reserve(f, f->synced_len)) {
            memcpy(f->data, f->synced, f->synced_len);
            f->len = f->synced_len;
        }
    }
}

giii_err_t giii_memfs_corrupt(giii_memfs_t *m, const char *path, size_t offset)
{
    int f = find_file(m, path);
    if (f < 0 || offset >= m->files[f].len) {
        return GIII_ERR_NOT_FOUND;
    }
    m->files[f].data[offset] ^= 0x10;
    if (m->files[f].synced != NULL && offset < m->files[f].synced_len) {
        m->files[f].synced[offset] ^= 0x10;
    }
    return GIII_OK;
}
