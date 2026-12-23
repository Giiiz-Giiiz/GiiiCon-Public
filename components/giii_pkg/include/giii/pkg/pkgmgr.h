/*
 * Package manager: one install / update / uninstall / rollback pipeline for
 * every package type (#8).
 *
 *   receive → bounded parse (container + manifest) → signature / identity
 *   → compatibility, dependencies, space → stage (extract + verify hashes)
 *   → move into /packages/<id>/<dir> → commit the package DB → activate
 *
 * The DB lives on internal flash and is written as a save slot, so the commit
 * is atomic and anchors integrity: each record pins the SHA-256 of the
 * package's signed metadata ("seal"), which in turn pins every file. Payloads
 * live on the SD card. Anything the DB does not reference is removed by
 * giii_pkgmgr_reconcile() at mount, so a half-installed package is never
 * shown as installed. Packages never run install hooks.
 */
#pragma once

#include "giii/core/supervisor.h"
#include "giii/pkg/container.h"
#include "giii/pkg/manifest.h"
#include "giii/storage/save.h"
#include "giii/trust.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_PKGDB_MAX 32

typedef struct {
    bool used;
    uint8_t type;
    uint8_t origin; /* giii_origin_t */
    char id[65];
    char version[32];
    char key[GIII_PKG_KEY_ID_MAX + 1];
    char dir[16];
    uint8_t meta[GIII_SHA256_LEN];
    uint8_t archive_sha256[GIII_SHA256_LEN];
    char prev_dir[16]; /* previous version kept for rollback ("" if none) */
    char prev_version[32];
    uint8_t prev_meta[GIII_SHA256_LEN];
    char deps[GIII_MANIFEST_MAX_DEPS][65];
    uint8_t dep_count;
} giii_pkgrec_t;

typedef struct {
    uint32_t next_dir;
    giii_pkgrec_t recs[GIII_PKGDB_MAX];
} giii_pkgdb_t;

typedef bool (*giii_runtime_query_fn)(void *ctx, const char *runtime);

typedef struct {
    const giii_fs_t *fs;   /* holds /packages, /staging, /data (SD) */
    giii_saves_t db_store; /* internal flash */
    giii_pkgdb_t *db;
    giii_runtime_query_fn runtime_available;
    giii_feature_query_fn feature_query;
    void *ctx;
    uint64_t space_margin;
} giii_pkgmgr_t;

typedef struct {
    giii_origin_t origin;  /* OFFICIAL, SIGNED_USB/LOCAL (decided by signature), DEV_PROJECT */
    const char *local_key; /* identity for unsigned packages, e.g. "local:my-project" */
    const uint8_t *expected_sha256; /* official index pin (#19); NULL for USB */
    bool allow_publisher_change;    /* owner confirmed replacing another author's package */
    bool allow_downgrade;
} giii_install_opts_t;

typedef struct {
    giii_manifest_t manifest;
    char key[GIII_PKG_KEY_ID_MAX + 1];
    bool updated;
    bool replaced_publisher;
    char why[192];
} giii_install_result_t;

typedef struct {
    uint16_t orphan_dirs;
    uint16_t orphan_packages;
    bool staging_cleared;
} giii_pkg_reconcile_t;

giii_err_t giii_pkgmgr_init(giii_pkgmgr_t *m, const giii_fs_t *pkgfs, const giii_fs_t *sysfs,
                            const char *db_dir);
void giii_pkgmgr_deinit(giii_pkgmgr_t *m);
giii_err_t giii_pkgmgr_reconcile(giii_pkgmgr_t *m, giii_pkg_reconcile_t *rep);
giii_err_t giii_pkgmgr_install(giii_pkgmgr_t *m, const char *archive,
                               const giii_install_opts_t *opts, giii_install_result_t *res);
giii_err_t giii_pkgmgr_uninstall(giii_pkgmgr_t *m, const char *id, bool keep_data, char *why,
                                 size_t why_len);
giii_err_t giii_pkgmgr_rollback(giii_pkgmgr_t *m, const char *id);
const giii_pkgrec_t *giii_pkgmgr_find(const giii_pkgmgr_t *m, const char *id);
/* Seal digest vs DB, then every file vs seal. Run before launching / applying. */
giii_err_t giii_pkgmgr_verify(giii_pkgmgr_t *m, const char *id, char *why, size_t why_len);
giii_err_t giii_pkgmgr_manifest(giii_pkgmgr_t *m, const char *id, giii_manifest_t *out);

/* Everything needed to launch an installed app through the supervisor. */
typedef struct {
    giii_manifest_t manifest;
    giii_pkgrec_t rec;
    const char *features[GIII_MANIFEST_MAX_FEATURES + 1];
    const char *intents[GIII_MANIFEST_MAX_INTENTS + 1];
    giii_app_desc_t desc;
} giii_launch_info_t;

giii_err_t giii_pkgmgr_launch_info(giii_pkgmgr_t *m, const char *id, giii_launch_info_t *out,
                                   char *why, size_t why_len);

#ifdef __cplusplus
}
#endif
