#include "giii/pkg/pkgmgr.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/sdk.h"
#include "giii/storage/path.h"

#define DB_SLOT "pkgdb"
#define DB_SCHEMA 1

static giii_err_t say(giii_err_t err, char *why, size_t len, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static giii_err_t say(giii_err_t err, char *why, size_t len, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return err;
}

static giii_err_t db_load(giii_pkgmgr_t *m)
{
    giii_save_info_t info;
    giii_err_t err = giii_save_read(&m->db_store, DB_SLOT, m->db, sizeof(*m->db), &info);
    if (err == GIII_ERR_NOT_FOUND) {
        memset(m->db, 0, sizeof(*m->db));
        return GIII_OK;
    }
    if (err == GIII_OK && (info.schema != DB_SCHEMA || info.length != sizeof(*m->db))) {
        err = GIII_ERR_INCOMPATIBLE;
    }
    return err;
}

static giii_err_t db_commit(giii_pkgmgr_t *m)
{
    return giii_save_write(&m->db_store, DB_SLOT, DB_SCHEMA, m->db, sizeof(*m->db));
}

giii_err_t giii_pkgmgr_init(giii_pkgmgr_t *m, const giii_fs_t *pkgfs, const giii_fs_t *sysfs,
                            const char *db_dir)
{
    memset(m, 0, sizeof(*m));
    m->fs = pkgfs;
    m->space_margin = (uint64_t)64 * 1024;
    m->db = calloc(1, sizeof(*m->db));
    if (m->db == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = giii_saves_init(&m->db_store, sysfs, db_dir, 3);
    if (err == GIII_OK) {
        err = db_load(m);
    }
    if (err == GIII_OK) {
        for (int a = 0; a < GIII_AREA_COUNT && err == GIII_OK; a++) {
            err = giii_fs_mkdirs(pkgfs, giii_area_dir((giii_area_t)a));
        }
    }
    if (err != GIII_OK) {
        giii_pkgmgr_deinit(m);
    }
    return err;
}

void giii_pkgmgr_deinit(giii_pkgmgr_t *m)
{
    free(m->db);
    m->db = NULL;
}

static giii_pkgrec_t *find(const giii_pkgmgr_t *m, const char *id)
{
    for (int i = 0; i < GIII_PKGDB_MAX; i++) {
        if (m->db->recs[i].used && strcmp(m->db->recs[i].id, id) == 0) {
            return (giii_pkgrec_t *)&m->db->recs[i];
        }
    }
    return NULL;
}

const giii_pkgrec_t *giii_pkgmgr_find(const giii_pkgmgr_t *m, const char *id)
{
    return find(m, id);
}

static bool exists(const giii_fs_t *fs, const char *path)
{
    giii_fs_stat_t st;
    return fs->stat(fs->ctx, path, &st) == GIII_OK;
}

static void remove_tree(const giii_fs_t *fs, const char *path)
{
    giii_fs_stat_t st;
    if (fs->stat(fs->ctx, path, &st) != GIII_OK) {
        return;
    }
    if (st.is_dir) {
        giii_fs_rmtree(fs, path);
    } else {
        fs->unlink(fs->ctx, path);
    }
}

typedef struct {
    giii_pkgmgr_t *m;
    const char *id; /* NULL while listing /packages itself */
    giii_pkg_reconcile_t *rep;
} rec_ctx_t;

static int pkg_entry_cb(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    (void)size;
    (void)is_dir;
    rec_ctx_t *rc = ctx;
    const giii_pkgrec_t *r = find(rc->m, rc->id);
    char keep1[24], keep2[24], keep3[24], keep4[24];
    (void)snprintf(keep1, sizeof(keep1), "%s", r->dir);
    (void)snprintf(keep2, sizeof(keep2), "%s.seal", r->dir);
    (void)snprintf(keep3, sizeof(keep3), "%s", r->prev_dir[0] ? r->prev_dir : "\x01");
    (void)snprintf(keep4, sizeof(keep4), "%s.seal", r->prev_dir[0] ? r->prev_dir : "\x01");
    if (strcmp(name, keep1) == 0 || strcmp(name, keep2) == 0 || strcmp(name, keep3) == 0 ||
        strcmp(name, keep4) == 0) {
        return 0;
    }
    char path[GIII_PATH_MAX];
    if (snprintf(path, sizeof(path), "/packages/%s/%s", rc->id, name) < (int)sizeof(path)) {
        remove_tree(rc->m->fs, path);
        rc->rep->orphan_dirs++;
    }
    return 0;
}

static int pkg_dir_cb(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    (void)size;
    rec_ctx_t *rc = ctx;
    char path[GIII_PATH_MAX];
    if (snprintf(path, sizeof(path), "/packages/%s", name) >= (int)sizeof(path)) {
        return 0;
    }
    if (!is_dir || find(rc->m, name) == NULL) {
        remove_tree(rc->m->fs, path);
        rc->rep->orphan_packages++;
        return 0;
    }
    rec_ctx_t inner = {.m = rc->m, .id = name, .rep = rc->rep};
    rc->m->fs->list(rc->m->fs->ctx, path, pkg_entry_cb, &inner);
    return 0;
}

giii_err_t giii_pkgmgr_reconcile(giii_pkgmgr_t *m, giii_pkg_reconcile_t *rep)
{
    giii_pkg_reconcile_t local;
    if (rep == NULL) {
        rep = &local;
    }
    memset(rep, 0, sizeof(*rep));
    rec_ctx_t rc = {.m = m, .rep = rep};
    giii_err_t err = m->fs->list(m->fs->ctx, "/packages", pkg_dir_cb, &rc);
    if (err != GIII_OK) {
        return err;
    }
    if (exists(m->fs, "/staging")) {
        err = giii_fs_rmtree(m->fs, "/staging");
        if (err == GIII_OK) {
            err = m->fs->mkdir(m->fs->ctx, "/staging");
        }
        rep->staging_cleared = true;
    }
    return err;
}

static bool dep_satisfied(const giii_pkgmgr_t *m, const giii_dep_t *d)
{
    const giii_pkgrec_t *r = find(m, d->id);
    if (r == NULL || (d->publisher_key[0] && strcmp(d->publisher_key, r->key) != 0)) {
        return false;
    }
    giii_semver_t v;
    if (giii_semver_parse(r->version, &v) != GIII_OK) {
        return false;
    }
    return giii_semver_cmp(&v, &d->min) >= 0 &&
           (d->below.major == 0xffff || giii_semver_cmp(&v, &d->below) < 0);
}

static giii_err_t check_compat(giii_pkgmgr_t *m, const giii_manifest_t *mf, char *why, size_t len)
{
    const giii_semver_t available = {GIII_SDK_VERSION_MAJOR, GIII_SDK_VERSION_MINOR,
                                     GIII_SDK_VERSION_PATCH, false};
    if (mf->sdk_min.major != available.major || giii_semver_cmp(&mf->sdk_min, &available) > 0) {
        return say(GIII_ERR_INCOMPATIBLE, why, len, "needs SDK %u.%u.%u, this OS has %u.%u.%u",
                   mf->sdk_min.major, mf->sdk_min.minor, mf->sdk_min.patch, GIII_SDK_VERSION_MAJOR,
                   GIII_SDK_VERSION_MINOR, GIII_SDK_VERSION_PATCH);
    }
    if (mf->has_sdk_exact && giii_semver_cmp(&mf->sdk_exact, &available) != 0) {
        return say(GIII_ERR_INCOMPATIBLE, why, len, "needs exact Experimental SDK %u.%u.%u",
                   mf->sdk_exact.major, mf->sdk_exact.minor, mf->sdk_exact.patch);
    }
    static const struct {
        const char *name;
        unsigned revision;
    } revisions[] = {
#define GIII_FEATURE_REVISION(name, maturity, revision) {name, revision},
#include "../../../sdk/abi/feature_revisions.inc"
#undef GIII_FEATURE_REVISION
    };
    for (uint8_t i = 0; i < mf->sdk_feature_count; i++) {
        const char *requirement = mf->sdk_features[i];
        bool found = false;
        for (size_t k = 0; k < sizeof(revisions) / sizeof(revisions[0]); k++) {
            char supported[32];
            int written = snprintf(supported, sizeof(supported), "%s@%u", revisions[k].name,
                                   revisions[k].revision);
            if (written < 0 || (size_t)written >= sizeof(supported)) {
                return say(GIII_ERR_OVERFLOW, why, len, "SDK feature revision exceeds limit");
            }
            if (strcmp(supported, requirement) == 0) {
                found = true;
                break;
            }
        }
        if (!found) {
            return say(GIII_ERR_INCOMPATIBLE, why, len, "unsupported SDK feature revision %s",
                       requirement);
        }
    }
    if (mf->runtime[0] && m->runtime_available != NULL &&
        !m->runtime_available(m->ctx, mf->runtime)) {
        return say(GIII_ERR_UNSUPPORTED, why, len, "runtime %s is not available", mf->runtime);
    }
    for (uint8_t i = 0; i < mf->required_count; i++) {
        giii_feature_status_t st = m->feature_query != NULL
                                       ? m->feature_query(m->ctx, mf->required[i])
                                       : GIII_FEATURE_SUPPORTED;
        if (st == GIII_FEATURE_UNSUPPORTED) {
            return say(GIII_ERR_UNSUPPORTED, why, len, "requires %s, which this device lacks",
                       mf->required[i]);
        }
    }
    for (uint8_t i = 0; i < mf->dep_count; i++) {
        if (!dep_satisfied(m, &mf->deps[i])) {
            const giii_dep_t *d = &mf->deps[i];
            return say(GIII_ERR_NOT_FOUND, why, len,
                       "missing dependency %s >= %u.%u.%u (install it first; it is never "
                       "downloaded automatically)",
                       d->id, d->min.major, d->min.minor, d->min.patch);
        }
    }
    return GIII_OK;
}

static giii_err_t move_away_data(giii_pkgmgr_t *m, const char *id)
{
    char data[GIII_PATH_MAX], keep[GIII_PATH_MAX + 16];
    giii_err_t err = giii_path_build(GIII_AREA_DATA, id, NULL, data, sizeof(data));
    if (err != GIII_OK || !exists(m->fs, data)) {
        return err;
    }
    (void)snprintf(keep, sizeof(keep), "/backup/%s.replaced", id);
    remove_tree(m->fs, keep);
    return m->fs->rename(m->fs->ctx, data, keep);
}

giii_err_t giii_pkgmgr_install(giii_pkgmgr_t *m, const char *archive,
                               const giii_install_opts_t *opts, giii_install_result_t *res)
{
    memset(res, 0, sizeof(*res));
    char *why = res->why;
    size_t wl = sizeof(res->why);
    giii_pkg_t p;
    giii_err_t err = giii_pkg_open(&p, m->fs, archive, why, wl);
    if (err != GIII_OK) {
        return err;
    }
    if (opts->expected_sha256 != NULL &&
        !giii_ct_equal(opts->expected_sha256, p.archive_sha256, GIII_SHA256_LEN)) {
        err = say(GIII_ERR_DENIED, why, wl, "package differs from %s",
                  opts->origin == GIII_ORIGIN_LOCAL ? "the one the owner approved"
                                                    : "the official index entry");
        goto out;
    }
    err = giii_manifest_parse(p.manifest, p.manifest_len, &res->manifest, why, wl);
    if (err != GIII_OK) {
        goto out;
    }
    const giii_manifest_t *mf = &res->manifest;
    giii_origin_t origin = opts->origin;
    if (p.is_signed) {
        memcpy(res->key, p.key_id, sizeof(res->key));
        if (origin == GIII_ORIGIN_LOCAL) {
            origin = GIII_ORIGIN_SIGNED_USB;
        }
    } else {
        if (origin == GIII_ORIGIN_OFFICIAL || origin == GIII_ORIGIN_SIGNED_USB) {
            err = say(GIII_ERR_DENIED, why, wl, "official packages must be signed");
            goto out;
        }
        char k[GIII_PKG_KEY_ID_MAX + 1];
        if (opts->local_key != NULL) {
            (void)snprintf(k, sizeof(k), "%s", opts->local_key);
        } else {
            (void)snprintf(k, sizeof(k), "local:%.40s", mf->id);
        }
        if (strncmp(k, "local:", 6) != 0) {
            err = say(GIII_ERR_INVALID_ARG, why, wl, "unsigned identity must be local:<...>");
            goto out;
        }
        memcpy(res->key, k, sizeof(res->key));
    }
    giii_pkgrec_t *old = find(m, mf->id);
    if (old != NULL) {
        if (strcmp(old->key, res->key) != 0) {
            if (!opts->allow_publisher_change) {
                err = say(GIII_ERR_DENIED, why, wl,
                          "%s is installed from another publisher (%s); the owner must "
                          "confirm replacing it",
                          mf->id, old->key);
                goto out;
            }
            res->replaced_publisher = true;
        } else {
            giii_semver_t cur;
            giii_semver_parse(old->version, &cur);
            if (giii_semver_cmp(&mf->version, &cur) <= 0 && !opts->allow_downgrade) {
                err = say(GIII_ERR_EXISTS, why, wl, "%s %s is already installed (%s)", mf->id,
                          mf->version_str, old->version);
                goto out;
            }
            res->updated = true;
        }
    }
    err = check_compat(m, mf, why, wl);
    if (err != GIII_OK) {
        goto out;
    }
    uint64_t free_b = 0, total = 0;
    if (m->fs->space(m->fs->ctx, &free_b, &total) == GIII_OK &&
        free_b < (uint64_t)p.payload_len + p.payload_offset + m->space_margin) {
        uint64_t need = (uint64_t)p.payload_len + p.payload_offset + m->space_margin;
        err = say(GIII_ERR_NO_SPACE, why, wl, "needs %llu bytes, %llu free",
                  (unsigned long long)need, (unsigned long long)free_b);
        goto out;
    }

    char dir[16], stage[GIII_PATH_MAX], final_dir[GIII_PATH_MAX], seal[GIII_PATH_MAX + 8];
    (void)snprintf(dir, sizeof(dir), "p%08x", (unsigned)++m->db->next_dir);
    (void)snprintf(stage, sizeof(stage), "/staging/%s.%s", mf->id, dir);
    (void)snprintf(final_dir, sizeof(final_dir), "/packages/%s/%s", mf->id, dir);
    (void)snprintf(seal, sizeof(seal), "%s.seal", final_dir);
    remove_tree(m->fs, stage);
    err = giii_fs_mkdirs(m->fs, stage);
    if (err == GIII_OK) {
        err = giii_pkg_extract(&p, m->fs, archive, stage, why, wl);
    }
    char pkgdir[GIII_PATH_MAX];
    (void)snprintf(pkgdir, sizeof(pkgdir), "/packages/%s", mf->id);
    if (err == GIII_OK) {
        err = giii_fs_mkdirs(m->fs, pkgdir);
    }
    if (err == GIII_OK) {
        err = m->fs->rename(m->fs->ctx, stage, final_dir);
    }
    if (err == GIII_OK) {
        err = giii_pkg_write_seal(&p, m->fs, seal);
    }
    if (err == GIII_OK && res->replaced_publisher) {
        /* Before the commit: another author's package must never see the old data. */
        err = move_away_data(m, mf->id);
    }
    if (err != GIII_OK) {
        remove_tree(m->fs, stage);
        remove_tree(m->fs, final_dir);
        remove_tree(m->fs, seal);
        if (why[0] == '\0') {
            say(err, why, wl, "install failed (%s)", giii_err_name(err));
        }
        goto out;
    }

    giii_pkgrec_t backup_rec;
    giii_pkgrec_t *r = old;
    char superseded[16] = "";
    if (r != NULL) {
        backup_rec = *r;
        if (!res->replaced_publisher) {
            memcpy(superseded, r->prev_dir, sizeof(superseded));
            memcpy(r->prev_dir, r->dir, sizeof(r->prev_dir));
            memcpy(r->prev_version, r->version, sizeof(r->prev_version));
            memcpy(r->prev_meta, r->meta, sizeof(r->prev_meta));
        } else {
            memcpy(superseded, r->dir, sizeof(superseded));
            r->prev_dir[0] = '\0';
        }
    } else {
        for (int i = 0; i < GIII_PKGDB_MAX && r == NULL; i++) {
            if (!m->db->recs[i].used) {
                r = &m->db->recs[i];
                memset(r, 0, sizeof(*r));
            }
        }
        if (r == NULL) {
            err = say(GIII_ERR_NO_SPACE, why, wl, "package database is full");
            remove_tree(m->fs, final_dir);
            remove_tree(m->fs, seal);
            goto out;
        }
    }
    r->used = true;
    r->type = mf->type;
    r->origin = (uint8_t)origin;
    memcpy(r->id, mf->id, sizeof(r->id));
    memcpy(r->version, mf->version_str, sizeof(r->version));
    memcpy(r->key, res->key, sizeof(r->key));
    memcpy(r->dir, dir, sizeof(r->dir));
    giii_pkg_meta_digest(&p, r->meta);
    memcpy(r->archive_sha256, p.archive_sha256, sizeof(r->archive_sha256));
    r->dep_count = mf->dep_count;
    for (uint8_t i = 0; i < mf->dep_count; i++) {
        memcpy(r->deps[i], mf->deps[i].id, sizeof(r->deps[i]));
    }
    err = db_commit(m); /* the commit point */
    if (err != GIII_OK) {
        if (old != NULL) {
            *old = backup_rec;
        } else {
            memset(r, 0, sizeof(*r));
        }
        say(err, why, wl, "could not commit the package database (%s)", giii_err_name(err));
        goto out; /* reconcile removes the unreferenced payload */
    }
    if (superseded[0]) {
        char path[GIII_PATH_MAX + 32];
        if (snprintf(path, sizeof(path), "%s/%s", pkgdir, superseded) < (int)sizeof(path)) {
            remove_tree(m->fs, path);
        }
        if (snprintf(path, sizeof(path), "%s/%s.seal", pkgdir, superseded) < (int)sizeof(path)) {
            remove_tree(m->fs, path);
        }
    }
out:
    giii_pkg_close(&p);
    return err;
}

giii_err_t giii_pkgmgr_uninstall(giii_pkgmgr_t *m, const char *id, bool keep_data, char *why,
                                 size_t why_len)
{
    giii_pkgrec_t *r = find(m, id);
    if (r == NULL) {
        return say(GIII_ERR_NOT_FOUND, why, why_len, "%s is not installed", id);
    }
    for (int i = 0; i < GIII_PKGDB_MAX; i++) {
        const giii_pkgrec_t *o = &m->db->recs[i];
        for (uint8_t k = 0; o->used && k < o->dep_count; k++) {
            if (strcmp(o->deps[k], id) == 0) {
                return say(GIII_ERR_BUSY, why, why_len, "%s is needed by %s", id, o->id);
            }
        }
    }
    giii_pkgrec_t saved = *r;
    memset(r, 0, sizeof(*r));
    giii_err_t err = db_commit(m);
    if (err != GIII_OK) {
        *r = saved;
        return err;
    }
    char path[GIII_PATH_MAX];
    (void)snprintf(path, sizeof(path), "/packages/%s", id);
    remove_tree(m->fs, path);
    if (!keep_data) {
        for (giii_area_t a = GIII_AREA_DATA; a <= GIII_AREA_CACHE; a = (giii_area_t)(a + 4)) {
            if (giii_path_build(a, id, NULL, path, sizeof(path)) == GIII_OK) {
                remove_tree(m->fs, path);
            }
        }
    }
    return GIII_OK;
}

giii_err_t giii_pkgmgr_rollback(giii_pkgmgr_t *m, const char *id)
{
    giii_pkgrec_t *r = find(m, id);
    if (r == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (r->prev_dir[0] == '\0') {
        return GIII_ERR_STATE;
    }
    giii_pkgrec_t saved = *r;
    char d[16], v[32];
    uint8_t meta[GIII_SHA256_LEN];
    memcpy(d, r->dir, sizeof(d));
    memcpy(v, r->version, sizeof(v));
    memcpy(meta, r->meta, sizeof(meta));
    memcpy(r->dir, r->prev_dir, sizeof(d));
    memcpy(r->version, r->prev_version, sizeof(v));
    memcpy(r->meta, r->prev_meta, sizeof(meta));
    memcpy(r->prev_dir, d, sizeof(d));
    memcpy(r->prev_version, v, sizeof(v));
    memcpy(r->prev_meta, meta, sizeof(meta));
    giii_err_t err = db_commit(m);
    if (err != GIII_OK) {
        *r = saved;
    }
    return err;
}

static giii_err_t open_active_seal(giii_pkgmgr_t *m, const giii_pkgrec_t *r, giii_pkg_t *p,
                                   char *why, size_t len)
{
    char seal[GIII_PATH_MAX];
    (void)snprintf(seal, sizeof(seal), "/packages/%s/%s.seal", r->id, r->dir);
    giii_err_t err = giii_pkg_open_seal(p, m->fs, seal, why, len);
    if (err != GIII_OK) {
        return err;
    }
    uint8_t d[GIII_SHA256_LEN];
    giii_pkg_meta_digest(p, d);
    if (!giii_ct_equal(d, r->meta, sizeof(d))) {
        giii_pkg_close(p);
        return say(GIII_ERR_CORRUPT, why, len, "%s metadata was modified on the card", r->id);
    }
    return GIII_OK;
}

giii_err_t giii_pkgmgr_verify(giii_pkgmgr_t *m, const char *id, char *why, size_t why_len)
{
    const giii_pkgrec_t *r = find(m, id);
    if (r == NULL) {
        return say(GIII_ERR_NOT_FOUND, why, why_len, "%s is not installed", id);
    }
    giii_pkg_t p;
    giii_err_t err = open_active_seal(m, r, &p, why, why_len);
    if (err != GIII_OK) {
        return err;
    }
    char dir[GIII_PATH_MAX];
    (void)snprintf(dir, sizeof(dir), "/packages/%s/%s", r->id, r->dir);
    err = giii_pkg_verify_tree(&p, m->fs, dir, why, why_len);
    giii_pkg_close(&p);
    return err;
}

giii_err_t giii_pkgmgr_manifest(giii_pkgmgr_t *m, const char *id, giii_manifest_t *out)
{
    const giii_pkgrec_t *r = find(m, id);
    if (r == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_pkg_t p;
    char why[96];
    giii_err_t err = open_active_seal(m, r, &p, why, sizeof(why));
    if (err == GIII_OK) {
        err = giii_manifest_parse(p.manifest, p.manifest_len, out, why, sizeof(why));
        giii_pkg_close(&p);
    }
    return err;
}

giii_err_t giii_pkgmgr_launch_info(giii_pkgmgr_t *m, const char *id, giii_launch_info_t *out,
                                   char *why, size_t why_len)
{
    memset(out, 0, sizeof(*out));
    const giii_pkgrec_t *r = find(m, id);
    if (r == NULL) {
        return say(GIII_ERR_NOT_FOUND, why, why_len, "%s is not installed", id);
    }
    if (r->type != GIII_PKG_APP && r->type != GIII_PKG_WIDGET && r->type != GIII_PKG_EXTENSION) {
        return say(GIII_ERR_INVALID_ARG, why, why_len, "%s is a %s, not something to run", id,
                   giii_pkg_type_name((giii_pkg_type_t)r->type));
    }
    giii_err_t err = giii_pkgmgr_verify(m, id, why, why_len); /* the card may have changed */
    if (err == GIII_OK) {
        err = giii_pkgmgr_manifest(m, id, &out->manifest);
    }
    if (err != GIII_OK) {
        return err;
    }
    out->rec = *r;
    const giii_manifest_t *mf = &out->manifest;
    for (uint8_t i = 0; i < mf->required_count; i++) {
        out->features[i] = mf->required[i];
    }
    for (uint8_t i = 0; i < mf->intent_count; i++) {
        out->intents[i] = mf->intents[i];
    }
    out->desc = (giii_app_desc_t){
        .id = mf->id,
        .publisher = mf->publisher,
        .publisher_key = out->rec.key,
        .origin = out->rec.origin,
        .sdk_min = giii_semver_sdk(&mf->sdk_min),
        .runtime = mf->runtime,
        .entry = mf->entry,
        .mem_request = mf->memory_request,
        .mem_min = mf->memory_min,
        .permissions = mf->permissions,
        .required_features = out->features,
        .intent_actions = out->intents,
        .background = mf->background,
    };
    return GIII_OK;
}
