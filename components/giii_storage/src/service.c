#include "giii/storage/service.h"

#include <stdio.h>
#include <string.h>

#include "giii/storage/backup.h"

static const char *package_of(giii_storage_t *st, giii_owner_t owner)
{
    giii_app_instance_t *a = giii_sup_app(st->sup, owner);
    return a != NULL && a->desc != NULL ? a->desc->id : NULL;
}

static giii_storage_usage_t *usage_of(giii_storage_t *st, giii_owner_t owner)
{
    if (owner == GIII_OWNER_OS || owner > st->sup->cfg.max_apps) {
        return NULL;
    }
    return &st->usage[owner - 1];
}

static void close_file(giii_storage_t *st, giii_storage_file_t *f)
{
    if (f->epoch == st->epoch && st->mounted) {
        if (f->writable) {
            st->fs.sync(st->fs.ctx, f->fd);
        }
        st->fs.close(st->fs.ctx, f->fd);
    }
    giii_htable_free(&st->sup->handles, f->handle, GIII_OWNER_OS);
    memset(f, 0, sizeof(*f));
}

static void on_owner_exit(void *ctx, giii_owner_t owner)
{
    giii_storage_t *st = ctx;
    for (int i = 0; i < GIII_STORAGE_MAX_FILES; i++) {
        if (st->files[i].used && st->files[i].owner == owner) {
            close_file(st, &st->files[i]);
        }
    }
    giii_storage_usage_t *u = usage_of(st, owner);
    if (u != NULL) {
        u->known = false; /* recomputed for whichever app gets this slot next */
        u->quota = 0;
    }
}

giii_err_t giii_storage_init(giii_storage_t *st, giii_supervisor_t *sup,
                             giii_storage_usage_t *usage, uint64_t default_quota)
{
    return giii_storage_init_named(st, sup, usage, default_quota, "giii.storage");
}

giii_err_t giii_storage_init_named(giii_storage_t *st, giii_supervisor_t *sup,
                                   giii_storage_usage_t *usage, uint64_t default_quota,
                                   const char *service_name)
{
    if (st == NULL || sup == NULL || usage == NULL || service_name == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(st, 0, sizeof(*st));
    memset(usage, 0, sizeof(*usage) * sup->cfg.max_apps);
    st->sup = sup;
    st->usage = usage;
    st->default_quota = default_quota;
    st->ops.hdr = (giii_service_header_t){.struct_size = sizeof(st->ops),
                                          .major = 0,
                                          .minor = 1,
                                          .maturity = GIII_MATURITY_EXPERIMENTAL};
    giii_service_desc_t d = {
        .name = service_name, .ops = &st->ops.hdr, .on_owner_exit = on_owner_exit, .ctx = st};
    return giii_registry_add(&sup->services, &d);
}

static void notify_all(giii_storage_t *st, int32_t mounted)
{
    for (uint16_t i = 1; i <= st->sup->cfg.max_apps; i++) {
        giii_app_instance_t *a = giii_sup_app(st->sup, i);
        if (a != NULL && a->state != GIII_APP_STOPPED && a->state != GIII_APP_FAILED) {
            giii_event_t ev = {.type = GIII_EVT_STORAGE_CHANGED, .a = mounted};
            giii_sup_post(st->sup, i, &ev);
        }
    }
}

giii_err_t giii_storage_mount(giii_storage_t *st, const giii_fs_t *fs, giii_mount_report_t *rep)
{
    if (st == NULL || fs == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    if (st->mounted) {
        return GIII_ERR_BUSY;
    }
    giii_mount_report_t local;
    if (rep == NULL) {
        rep = &local;
    }
    memset(rep, 0, sizeof(*rep));
    st->fs = *fs;
    for (int a = 0; a < GIII_AREA_COUNT; a++) {
        giii_err_t err = giii_fs_mkdirs(&st->fs, giii_area_dir((giii_area_t)a));
        if (err != GIII_OK) {
            return err;
        }
    }
    giii_err_t err = giii_backup_reconcile(&st->fs);
    if (err != GIII_OK) {
        return err;
    }
    err = giii_fs_mkdirs(&st->fs, giii_area_dir(GIII_AREA_STAGING));
    if (err != GIII_OK) {
        return err;
    }
    st->epoch++;
    st->mounted = true;
    st->readonly = false;
    for (uint16_t i = 0; i < st->sup->cfg.max_apps; i++) {
        st->usage[i].known = false;
    }
    notify_all(st, 1);
    return GIII_OK;
}

giii_err_t giii_storage_mount_readonly(giii_storage_t *st, const giii_fs_t *fs)
{
    if (st == NULL || fs == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    if (st->mounted) {
        return GIII_ERR_BUSY;
    }
    st->fs = *fs;
    st->epoch++;
    st->mounted = true;
    st->readonly = true;
    for (uint16_t i = 0; i < st->sup->cfg.max_apps; i++) {
        st->usage[i].known = false;
    }
    notify_all(st, 1);
    return GIII_OK;
}

void giii_storage_unmount(giii_storage_t *st)
{
    if (!st->mounted) {
        return;
    }
    for (int i = 0; i < GIII_STORAGE_MAX_FILES; i++) {
        giii_storage_file_t *f = &st->files[i];
        if (f->used && f->epoch == st->epoch) {
            st->fs.close(st->fs.ctx, f->fd); /* handle stays, but is now UNAVAILABLE */
        }
    }
    st->mounted = false;
    notify_all(st, 0);
}

static giii_err_t ensure_usage(giii_storage_t *st, giii_owner_t owner, const char *pkg)
{
    giii_storage_usage_t *u = usage_of(st, owner);
    if (u == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    if (u->known) {
        return GIII_OK;
    }
    static const giii_area_t counted[] = {GIII_AREA_DATA, GIII_AREA_CACHE};
    uint64_t total = 0;
    for (size_t i = 0; i < sizeof(counted) / sizeof(counted[0]); i++) {
        giii_area_t a = counted[i];
        char dir[GIII_PATH_MAX];
        giii_fs_stat_t s;
        uint64_t n = 0;
        if (giii_path_build(a, pkg, NULL, dir, sizeof(dir)) == GIII_OK &&
            st->fs.stat(st->fs.ctx, dir, &s) == GIII_OK &&
            giii_fs_du(&st->fs, dir, &n) == GIII_OK) {
            total += n;
        }
    }
    u->used = total;
    if (u->quota == 0) {
        u->quota = st->default_quota;
    }
    u->known = true;
    return GIII_OK;
}

giii_err_t giii_storage_open(giii_storage_t *st, giii_owner_t owner, giii_area_t area,
                             const char *rel, uint32_t flags, giii_handle_t *out)
{
    if (!st->mounted) {
        return GIII_ERR_UNAVAILABLE;
    }
    const char *pkg = package_of(st, owner);
    if (pkg == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    bool write =
        (flags & (GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE | GIII_FS_APPEND)) != 0;
    if (write && st->readonly) {
        return GIII_ERR_DENIED;
    }
    switch (area) {
    case GIII_AREA_DATA:
    case GIII_AREA_CACHE:
        break;
    case GIII_AREA_PACKAGES:
        if (write) {
            return GIII_ERR_DENIED; /* installed payloads are immutable */
        }
        break;
    default:
        return GIII_ERR_DENIED; /* media/staging/backup: only via OS-granted handles */
    }
    char path[GIII_PATH_MAX];
    giii_err_t err = giii_path_build(area, pkg, rel, path, sizeof(path));
    if (err != GIII_OK) {
        return err;
    }
    if (write) {
        err = ensure_usage(st, owner, pkg);
        if (err != GIII_OK) {
            return err;
        }
        char dir[GIII_PATH_MAX];
        memcpy(dir, path, sizeof(dir));
        char *slash = strrchr(dir, '/');
        *slash = '\0';
        err = giii_fs_mkdirs(&st->fs, dir);
        if (err != GIII_OK) {
            return err;
        }
    }
    giii_storage_file_t *f = NULL;
    for (int i = 0; i < GIII_STORAGE_MAX_FILES && f == NULL; i++) {
        if (!st->files[i].used) {
            f = &st->files[i];
        }
    }
    if (f == NULL) {
        return GIII_ERR_QUOTA;
    }
    giii_fs_stat_t s;
    uint64_t before = st->fs.stat(st->fs.ctx, path, &s) == GIII_OK ? s.size : 0;
    int fd = st->fs.open(st->fs.ctx, path, write ? flags | GIII_FS_WRITE : flags | GIII_FS_READ);
    if (fd < 0) {
        return (giii_err_t)fd;
    }
    err = giii_htable_alloc(&st->sup->handles, GIII_HTYPE_FILE, owner, f, out);
    if (err != GIII_OK) {
        st->fs.close(st->fs.ctx, fd);
        return err;
    }
    f->used = true;
    f->writable = write;
    f->owner = owner;
    f->fd = fd;
    f->epoch = st->epoch;
    f->size = (flags & GIII_FS_TRUNCATE) ? 0 : before;
    f->handle = *out;
    if ((flags & GIII_FS_TRUNCATE) && before > 0) {
        giii_storage_usage_t *u = usage_of(st, owner);
        u->used = u->used > before ? u->used - before : 0;
    }
    return GIII_OK;
}

static bool owns_file(const giii_storage_t *st, const void *obj)
{
    for (int i = 0; i < GIII_STORAGE_MAX_FILES; i++) {
        if (obj == &st->files[i] && st->files[i].used) {
            return true;
        }
    }
    return false;
}

static giii_storage_file_t *file_of(giii_storage_t *st, giii_owner_t owner, giii_handle_t h,
                                    giii_err_t *err)
{
    void *obj = NULL;
    *err = giii_htable_get(&st->sup->handles, h, GIII_HTYPE_FILE, owner, &obj);
    if (*err != GIII_OK) {
        return NULL;
    }
    if (!owns_file(st, obj)) {
        *err = GIII_ERR_STALE_HANDLE;
        return NULL;
    }
    giii_storage_file_t *f = obj;
    if (!st->mounted || f->epoch != st->epoch) {
        *err = GIII_ERR_UNAVAILABLE;
        return NULL;
    }
    return f;
}

long giii_storage_read(giii_storage_t *st, giii_owner_t owner, giii_handle_t h, void *buf,
                       size_t len)
{
    giii_err_t err;
    giii_storage_file_t *f = file_of(st, owner, h, &err);
    if (f == NULL) {
        return err;
    }
    return st->fs.read(st->fs.ctx, f->fd, buf, len);
}

long giii_storage_write(giii_storage_t *st, giii_owner_t owner, giii_handle_t h, const void *buf,
                        size_t len)
{
    giii_err_t err;
    giii_storage_file_t *f = file_of(st, owner, h, &err);
    if (f == NULL) {
        return err;
    }
    if (!f->writable || st->readonly) {
        return GIII_ERR_DENIED;
    }
    giii_storage_usage_t *u = usage_of(st, owner);
    /* Conservative: count every byte as growth (appends / sequential writes are the norm). */
    if (!f->shared_media && u->quota > 0 && (u->used > u->quota || len > u->quota - u->used)) {
        return GIII_ERR_QUOTA;
    }
    long n = st->fs.write(st->fs.ctx, f->fd, buf, len);
    if (n > 0) {
        if (!f->shared_media) {
            u->used += (uint64_t)n;
        }
        f->size += (uint64_t)n;
    }
    return n;
}

giii_err_t giii_storage_close(giii_storage_t *st, giii_owner_t owner, giii_handle_t h)
{
    void *obj = NULL;
    giii_err_t err = giii_htable_get(&st->sup->handles, h, GIII_HTYPE_FILE, owner, &obj);
    if (err != GIII_OK) {
        return err;
    }
    if (!owns_file(st, obj)) {
        return GIII_ERR_STALE_HANDLE;
    }
    close_file(st, obj);
    return GIII_OK;
}

giii_err_t giii_storage_remove(giii_storage_t *st, giii_owner_t owner, giii_area_t area,
                               const char *rel)
{
    if (!st->mounted) {
        return GIII_ERR_UNAVAILABLE;
    }
    if (st->readonly) {
        return GIII_ERR_DENIED;
    }
    if (area != GIII_AREA_DATA && area != GIII_AREA_CACHE) {
        return GIII_ERR_DENIED;
    }
    const char *pkg = package_of(st, owner);
    if (pkg == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    char path[GIII_PATH_MAX];
    giii_err_t err = giii_path_build(area, pkg, rel, path, sizeof(path));
    if (err != GIII_OK) {
        return err;
    }
    giii_fs_stat_t s;
    err = st->fs.stat(st->fs.ctx, path, &s);
    if (err != GIII_OK) {
        return err;
    }
    err = s.is_dir ? giii_fs_rmtree(&st->fs, path) : st->fs.unlink(st->fs.ctx, path);
    if (err == GIII_OK) {
        giii_storage_usage_t *u = usage_of(st, owner);
        u->known = false; /* recompute lazily */
    }
    return err;
}

giii_err_t giii_storage_set_quota(giii_storage_t *st, giii_owner_t owner, uint64_t quota)
{
    giii_storage_usage_t *u = usage_of(st, owner);
    if (u == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    u->quota = quota;
    return GIII_OK;
}

giii_err_t giii_storage_usage(giii_storage_t *st, giii_owner_t owner, uint64_t *used,
                              uint64_t *quota, uint64_t *free_bytes)
{
    if (!st->mounted) {
        return GIII_ERR_UNAVAILABLE;
    }
    const char *pkg = package_of(st, owner);
    if (pkg == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_err_t err = ensure_usage(st, owner, pkg);
    if (err != GIII_OK) {
        return err;
    }
    giii_storage_usage_t *u = usage_of(st, owner);
    uint64_t total = 0;
    *used = u->used;
    *quota = u->quota;
    return st->fs.space(st->fs.ctx, free_bytes, &total);
}

giii_err_t giii_storage_saves(giii_storage_t *st, giii_owner_t owner, giii_saves_t *out)
{
    if (!st->mounted) {
        return GIII_ERR_UNAVAILABLE;
    }
    if (st->readonly) {
        return GIII_ERR_DENIED; /* saves API can write and reconcile */
    }
    const char *pkg = package_of(st, owner);
    if (pkg == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    char dir[GIII_PATH_MAX];
    giii_err_t err = giii_path_build(GIII_AREA_DATA, pkg, ".saves", dir, sizeof(dir));
    if (err != GIII_OK) {
        return err;
    }
    return giii_saves_init(out, &st->fs, dir, 3);
}

giii_err_t giii_storage_grant_media(giii_storage_t *st, giii_owner_t owner, const char *rel,
                                    uint32_t flags, giii_handle_t *out)
{
    if (st == NULL || out == NULL || giii_path_check_relative(rel) != GIII_OK) {
        return GIII_ERR_INVALID_ARG;
    }
    const uint32_t allowed = GIII_FS_READ | GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_EXCLUSIVE;
    if ((flags & ~allowed) != 0 || (flags & (GIII_FS_READ | GIII_FS_WRITE)) == 0 ||
        ((flags & GIII_FS_CREATE) && (!(flags & GIII_FS_WRITE) || !(flags & GIII_FS_EXCLUSIVE)))) {
        return GIII_ERR_INVALID_ARG;
    }
    if (!st->mounted) {
        return GIII_ERR_UNAVAILABLE;
    }
    if ((flags & GIII_FS_WRITE) && st->readonly) {
        return GIII_ERR_DENIED;
    }
    if (package_of(st, owner) == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    char path[GIII_PATH_MAX];
    (void)snprintf(path, sizeof(path), "/media/%s", rel);
    for (char *c = path; *c != '\0'; c++) {
        if (*c >= 'A' && *c <= 'Z') {
            *c = (char)(*c + ('a' - 'A'));
        }
    }
    giii_storage_file_t *f = NULL;
    for (int i = 0; i < GIII_STORAGE_MAX_FILES && f == NULL; i++) {
        if (!st->files[i].used) {
            f = &st->files[i];
        }
    }
    if (f == NULL) {
        return GIII_ERR_QUOTA;
    }
    giii_fs_stat_t stat = {0};
    giii_err_t err = st->fs.stat(st->fs.ctx, path, &stat);
    if (err == GIII_OK && stat.is_dir) {
        return GIII_ERR_DENIED;
    }
    if (err != GIII_OK && !(err == GIII_ERR_NOT_FOUND && (flags & GIII_FS_CREATE))) {
        return err;
    }
    int fd = st->fs.open(st->fs.ctx, path, flags);
    if (fd < 0) {
        return (giii_err_t)fd;
    }
    err = giii_htable_alloc(&st->sup->handles, GIII_HTYPE_FILE, owner, f, out);
    if (err != GIII_OK) {
        st->fs.close(st->fs.ctx, fd);
        return err;
    }
    *f = (giii_storage_file_t){.used = true,
                               .writable = (flags & GIII_FS_WRITE) != 0,
                               .shared_media = true,
                               .owner = owner,
                               .fd = fd,
                               .epoch = st->epoch,
                               .size = err == GIII_OK ? stat.size : 0,
                               .handle = *out};
    return GIII_OK;
}
