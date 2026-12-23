/*
 * Official library index, device side (#19, ADR-009).
 *
 * Verifies the signed metadata built by `giii index build`
 * (tools/src/giii_tools/index.py is the reference) and keeps the last trusted
 * copy on internal flash:
 *
 *   root chain (N+1 signed by root N and by itself) -> timestamp -> snapshot
 *   -> catalog shards -> archives (pinned by SHA-256 and length)
 *
 * Rejected: bad signatures or keys root does not list, versions older than the
 * trusted ones (rollback), expired metadata, anything longer than its pin or
 * its role's maximum, hashes that do not match. A rejected refresh changes
 * nothing: the cached catalog and every installed app keep working offline.
 *
 * Only packages listed in the index can be installed through this API; there
 * is no "install from URL". Dependencies resolve inside the index only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/pkg/pkgmgr.h"
#include "giii/storage/fs.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { GIII_IDX_ROOT = 1, GIII_IDX_TIMESTAMP = 2, GIII_IDX_SNAPSHOT = 3, GIII_IDX_TARGETS = 4 };

#define GIII_IDX_MAX_KEYS 8
#define GIII_IDX_MAX_SIGS 8
#define GIII_IDX_MAX_SHARDS 24
#define GIII_IDX_MAX_REVOKED_KEYS 8
#define GIII_IDX_MAX_MIRRORS 4
#define GIII_IDX_MAX_DEPS 8
#define GIII_IDX_BUF (65536 + 12 + GIII_IDX_MAX_SIGS * 80)

uint32_t giii_idx_max_len(uint8_t role);

/* --- envelope ------------------------------------------------------------------------------ */

typedef struct {
    uint8_t role;
    const uint8_t *payload;
    uint32_t len;
    uint8_t nsig;
    const uint8_t *sigs; /* nsig x (16-byte key id, 64-byte signature) */
} giii_gix_t;

giii_err_t giii_gix_open(const uint8_t *blob, size_t len, uint8_t role, giii_gix_t *out);

typedef struct {
    uint8_t id[16];
    uint8_t pub[32];
} giii_idx_key_t;

typedef struct {
    uint8_t key[GIII_IDX_MAX_KEYS]; /* indexes into root.keys */
    uint8_t nkeys;
    uint8_t threshold;
} giii_idx_role_t;

typedef struct {
    uint32_t version;
    int64_t expires;
    giii_idx_key_t keys[GIII_IDX_MAX_KEYS];
    uint8_t nkeys;
    giii_idx_role_t roles[5]; /* by GIII_IDX_* */
} giii_idx_root_t;

giii_err_t giii_idx_root_parse(const giii_gix_t *g, giii_idx_root_t *out);
/* Threshold of distinct valid signatures by keys `root` lists for `role`. */
giii_err_t giii_idx_check_sigs(const giii_gix_t *g, const giii_idx_root_t *root, uint8_t role);

typedef struct {
    uint32_t version;
    int64_t expires;
    uint32_t snap_version;
    uint32_t snap_len;
    uint8_t snap_sha[32];
} giii_idx_timestamp_t;

typedef struct {
    char name[24];
    uint32_t version;
    uint32_t length;
    uint8_t sha[32];
} giii_idx_shardref_t;

typedef struct {
    uint32_t version;
    int64_t expires;
    giii_idx_shardref_t shards[GIII_IDX_MAX_SHARDS];
    uint8_t nshards;
    char revoked_keys[GIII_IDX_MAX_REVOKED_KEYS][49];
    uint8_t nrevoked_keys;
    char mirrors[GIII_IDX_MAX_MIRRORS][96];
    uint8_t nmirrors;
} giii_idx_snapshot_t;

/* --- catalog entries ------------------------------------------------------------------------ */

typedef struct {
    char id[65];
    char min[32];
    char below[32];
} giii_idx_dep_t;

typedef struct {
    char id[65];
    uint8_t type; /* giii_pkg_type_t */
    char version[32];
    char publisher[65];
    char key[49];
    char name[65];
    char summary[161];
    char runtime[16];
    char sdk_min[32];
    char path[96];
    uint8_t sha[32];
    uint32_t length;
    bool has_icon;
    uint8_t icon_sha[32];
    bool reviewed; /* staff ran it ("signed" is shown apart from this) */
    bool revoked;
    char revoke_reason[96];
    giii_idx_dep_t deps[GIII_IDX_MAX_DEPS];
    uint8_t ndeps;
} giii_idx_entry_t;

/* --- client ---------------------------------------------------------------------------------- */

/* Streams `name` (relative to the index base: "timestamp.gix", "blobs/<sha>.giii") from
 * byte `offset`; at most `max_total` bytes in total (the device's pin) are accepted. */
typedef giii_err_t (*giii_idx_sink_fn)(void *sink_ctx, const uint8_t *data, size_t len);
typedef giii_err_t (*giii_idx_get_fn)(void *ctx, const char *name, uint64_t offset,
                                      uint32_t max_total, giii_idx_sink_fn sink, void *sink_ctx);

typedef struct {
    const giii_fs_t *fs;   /* trusted state (internal flash) */
    const char *dir;       /* e.g. "/data/dev.giiicon.os/index" */
    const uint8_t *anchor; /* built-in root (trust anchor) */
    size_t anchor_len;
    giii_idx_get_fn get;
    void *get_ctx;
    /* Wall clock (epoch s) and whether it can be trusted (network / RTC that kept time). */
    int64_t (*now)(void *ctx, bool *trusted);
    void *now_ctx;
    int64_t build_epoch; /* the firmware is not older than this */
} giii_index_config_t;

typedef struct {
    giii_index_config_t cfg;
    giii_idx_root_t root;
    giii_idx_timestamp_t ts;
    giii_idx_snapshot_t snap;
    bool have_ts, have_snap;
    int64_t floor_s;      /* newest trusted time seen (persisted), never below build_epoch */
    bool time_unverified; /* the last refresh / check ran without a trusted clock */
    uint8_t *buf;         /* GIII_IDX_BUF, heap */
    uint32_t refreshes, rejected;
    char why[200];
} giii_index_t;

giii_err_t giii_index_init(giii_index_t *x, const giii_index_config_t *cfg);
void giii_index_deinit(giii_index_t *x);
/* One update from the network. On any rejection the trusted state is unchanged. */
giii_err_t giii_index_refresh(giii_index_t *x);
/* The cached metadata is not expired (installs need this; browsing does not). */
bool giii_index_fresh(giii_index_t *x);
/* Catalog pages across shards, in snapshot order. type < 0: every type. */
giii_err_t giii_index_list(giii_index_t *x, int type, uint32_t from, giii_idx_entry_t *out,
                           uint32_t max, uint32_t *count, uint32_t *next);
/* `version` NULL: the newest version that is not revoked. */
giii_err_t giii_index_find(giii_index_t *x, const char *id, const char *version,
                           giii_idx_entry_t *out);
bool giii_index_key_revoked(const giii_index_t *x, const char *key);

typedef struct {
    giii_idx_entry_t items[GIII_IDX_MAX_DEPS + 1]; /* dependencies first, the package last */
    uint8_t n;
} giii_idx_plan_t;

/* What has to be downloaded for `id` (installed dependencies that satisfy are skipped). */
giii_err_t giii_index_plan(giii_index_t *x, giii_pkgmgr_t *pm, const char *id,
                           giii_idx_plan_t *plan);

typedef struct {
    void (*progress)(void *ctx, uint32_t done, uint32_t total);
    volatile bool *cancel;
    void *ctx;
    uint8_t retries; /* default 3; resumes from what is on disk */
} giii_idx_download_opts_t;

/* Downloads to `dst` on `fs` (via dst.part, resumable); length and SHA-256 must match. */
giii_err_t giii_index_download(giii_index_t *x, const giii_idx_entry_t *e, const giii_fs_t *fs,
                               const char *dst, const giii_idx_download_opts_t *opts);
/* Installs a downloaded archive: refuses revoked versions and keys, pins the SHA-256.
 * replace: the owner confirmed replacing the same id installed from another publisher (#6);
 * without it that is refused with GIII_ERR_DENIED. */
giii_err_t giii_index_install(giii_index_t *x, giii_pkgmgr_t *pm, const giii_idx_entry_t *e,
                              const char *archive, bool replace, giii_install_result_t *res);
/* Newer, non-revoked index versions of an installed official package (*out empty if none). */
giii_err_t giii_index_update_for(giii_index_t *x, giii_pkgmgr_t *pm, const char *id,
                                 giii_idx_entry_t *out);

#ifdef __cplusplus
}
#endif
