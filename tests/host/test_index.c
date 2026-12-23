#include <dirent.h>
#include <sys/stat.h>

#include "giii/crypto.h"
#include "giii/index/fetch_fs.h"
#include "giii/index/index.h"
#include "giii_test.h"
#include "pkg_helpers.h"

#define NOW 1790000000LL
#define DAY 86400LL

static giii_memfs_t sd_mem, sys_mem, site_mem;
static giii_fs_t sd, sys, site;
static giii_pkgmgr_t pm;
static giii_index_t idx;
static giii_idx_fs_site_t fetcher;
static int64_t clock_now;
static bool clock_trusted;
static uint8_t *anchor;
static long anchor_len;

static int64_t now_fn(void *ctx, bool *trusted)
{
    (void)ctx;
    *trusted = clock_trusted;
    return clock_now;
}

/* Copies tests/fixtures/index/<name> into the memfs site at /<dst>. */
static void copy_tree(const char *host, const char *dst)
{
    DIR *d = opendir(host);
    CHECK(d != NULL);
    if (d == NULL) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') {
            continue;
        }
        char hp[512], mp[512];
        (void)snprintf(hp, sizeof(hp), "%s/%s", host, e->d_name);
        (void)snprintf(mp, sizeof(mp), "%s/%s", dst, e->d_name);
        struct stat st;
        stat(hp, &st);
        if (S_ISDIR(st.st_mode)) {
            copy_tree(hp, mp);
        } else {
            uint8_t *buf;
            long n = read_host_file(hp, &buf);
            put_bytes(&site, mp, buf, (size_t)n);
            free(buf);
        }
    }
    closedir(d);
}

static void serve(const char *name)
{
    giii_memfs_free(&site_mem);
    giii_memfs_init(&site_mem, &site, 8u << 20);
    char host[256];
    (void)snprintf(host, sizeof(host), "%s/index/%s", GIII_FIXTURES, name);
    copy_tree(host, "/site");
}

static giii_feature_status_t features(void *ctx, const char *f)
{
    (void)ctx;
    (void)f;
    return GIII_FEATURE_SUPPORTED;
}

static bool runtimes(void *ctx, const char *rt)
{
    (void)ctx;
    return strcmp(rt, "native-builtin") == 0;
}

static void open_index(void)
{
    giii_index_deinit(&idx);
    giii_index_config_t cfg = {.fs = &sys,
                               .dir = "/data/dev.giiicon.os/index",
                               .anchor = anchor,
                               .anchor_len = (size_t)anchor_len,
                               .get = giii_idx_fs_get,
                               .get_ctx = &fetcher,
                               .now = now_fn,
                               .build_epoch = NOW - 100};
    CHECK(giii_index_init(&idx, &cfg) == GIII_OK);
}

static void setup(void)
{
    giii_pkgmgr_deinit(&pm);
    giii_memfs_free(&sd_mem);
    giii_memfs_free(&sys_mem);
    giii_memfs_init(&sd_mem, &sd, 8u << 20);
    giii_memfs_init(&sys_mem, &sys, 2u << 20);
    memset(&pm, 0, sizeof(pm));
    CHECK(giii_pkgmgr_init(&pm, &sd, &sys, "/data/dev.giiicon.os/pkgdb") == GIII_OK);
    pm.feature_query = features;
    pm.runtime_available = runtimes;
    CHECK(giii_pkgmgr_reconcile(&pm, NULL) == GIII_OK);
    if (anchor == NULL) {
        char p[256];
        (void)snprintf(p, sizeof(p), "%s/index/site1/root/1.gix", GIII_FIXTURES);
        anchor_len = read_host_file(p, &anchor);
        CHECK(anchor_len > 0);
    }
    fetcher = (giii_idx_fs_site_t){.fs = &site, .root = "/site"};
    clock_now = NOW;
    clock_trusted = true;
    serve("site1");
    open_index();
}

static giii_err_t get_and_install(const char *id, const char *version)
{
    giii_idx_entry_t e;
    giii_err_t err = giii_index_find(&idx, id, version, &e);
    if (err != GIII_OK) {
        return err;
    }
    err = giii_index_download(&idx, &e, &sd, "/staging/dl.giii", NULL);
    if (err != GIII_OK) {
        return err;
    }
    giii_install_result_t res;
    err = giii_index_install(&idx, &pm, &e, "/staging/dl.giii", false, &res);
    if (err != GIII_OK) {
        fprintf(stderr, "  install %s: %s (%s)\n", id, giii_err_name(err), idx.why);
    }
    return err;
}

static void test_fresh_device_installs_from_the_index(void)
{
    setup();
    CHECK(!giii_index_fresh(&idx));
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    CHECK(giii_index_fresh(&idx) && idx.root.version == 1 && idx.snap.nshards == 3);
    giii_idx_entry_t list[8];
    uint32_t n = 0, next = 0;
    CHECK(giii_index_list(&idx, -1, 0, list, 8, &n, &next) == GIII_OK && n == 3);
    CHECK(next == UINT32_MAX);
    CHECK(giii_index_list(&idx, -1, 0, list, 2, &n, &next) == GIII_OK && n == 2 && next == 2);
    CHECK(giii_index_list(&idx, -1, next, list, 2, &n, &next) == GIII_OK && n == 1);
    CHECK(giii_index_list(&idx, GIII_PKG_THEME, 0, list, 8, &n, &next) == GIII_OK && n == 1);
    CHECK(strcmp(list[0].id, "dev.giiicon.samples.retro") == 0 && !list[0].reviewed);

    /* The profile pulls its theme from the index, dependency first. */
    giii_idx_plan_t plan;
    CHECK(giii_index_plan(&idx, &pm, "dev.giiicon.samples.night", &plan) == GIII_OK);
    CHECK(plan.n == 2 && strcmp(plan.items[0].id, "dev.giiicon.samples.retro") == 0);
    for (int i = 0; i < plan.n; i++) {
        CHECK(get_and_install(plan.items[i].id, plan.items[i].version) == GIII_OK);
    }
    const giii_pkgrec_t *rec = giii_pkgmgr_find(&pm, "dev.giiicon.samples.night");
    CHECK(rec != NULL && rec->origin == GIII_ORIGIN_OFFICIAL);
    CHECK(giii_index_plan(&idx, &pm, "dev.giiicon.samples.night", &plan) == GIII_OK &&
          plan.n == 1); /* the theme is installed now */
    CHECK(get_and_install("dev.giiicon.samples.hello", NULL) == GIII_OK);

    /* Not listed: no network install, whatever the id. */
    CHECK(giii_index_plan(&idx, &pm, "dev.giiicon.tests.hello", &plan) == GIII_ERR_NOT_FOUND);
    CHECK_CONTAINS(idx.why, "USB can still install it");
}

static void test_updates_revocation_rotation_and_persistence(void)
{
    setup();
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    CHECK(get_and_install("dev.giiicon.samples.hello", NULL) == GIII_OK);
    serve("site2");
    clock_now = NOW + DAY;
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    giii_idx_entry_t e;
    CHECK(giii_index_find(&idx, "dev.giiicon.samples.hello", NULL, &e) == GIII_OK);
    CHECK(strcmp(e.version, "0.2.0") == 0);
    CHECK(giii_index_find(&idx, "dev.giiicon.samples.hello", "0.1.0", &e) == GIII_OK);
    CHECK(e.revoked);
    CHECK_CONTAINS(e.revoke_reason, "crashes");
    giii_install_result_t res;
    CHECK(giii_index_install(&idx, &pm, &e, "/nowhere", false, &res) == GIII_ERR_DENIED);
    CHECK(giii_index_update_for(&idx, &pm, "dev.giiicon.samples.hello", &e) == GIII_OK);
    CHECK(strcmp(e.version, "0.2.0") == 0);
    CHECK(get_and_install("dev.giiicon.samples.hello", NULL) == GIII_OK);
    CHECK(strcmp(giii_pkgmgr_find(&pm, "dev.giiicon.samples.hello")->version, "0.2.0") == 0);

    /* Root rotation (new timestamp key); the chain is stored and re-verified at boot. */
    serve("site3");
    clock_now = NOW + 2 * DAY;
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    CHECK(idx.root.version == 2);
    fetcher.root = "/gone"; /* offline from now on */
    open_index();
    CHECK(idx.root.version == 2 && idx.have_snap);
    CHECK(giii_index_refresh(&idx) != GIII_OK);
    CHECK(giii_index_find(&idx, "dev.giiicon.samples.retro", NULL, &e) == GIII_OK);
    CHECK(giii_index_fresh(&idx)); /* cached and still valid: installs keep working offline */
}

static void test_rollback_expiry_and_clock(void)
{
    setup();
    serve("site2");
    clock_now = NOW + DAY;
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    uint32_t snap = idx.snap.version;
    serve("site1"); /* an older, validly signed index */
    CHECK(giii_index_refresh(&idx) == GIII_ERR_DENIED);
    CHECK_CONTAINS(idx.why, "rollback");
    CHECK(idx.snap.version == snap);
    serve("site2");
    uint8_t *old;
    char op[256];
    (void)snprintf(op, sizeof(op), "%s/index/old-timestamp.gix", GIII_FIXTURES);
    long on = read_host_file(op, &old);
    put_bytes(&site, "/site/timestamp.gix", old, (size_t)on);
    free(old);
    CHECK(giii_index_refresh(&idx) == GIII_ERR_DENIED);
    CHECK_CONTAINS(idx.why, "timestamp rollback");

    /* Expired metadata is refused with a trusted clock... */
    setup();
    clock_now = NOW + 3 * DAY;
    CHECK(giii_index_refresh(&idx) == GIII_ERR_STATE);
    CHECK_CONTAINS(idx.why, "expired");
    /* ...and accepted without one, flagged, never earlier than the build. */
    clock_trusted = false;
    clock_now = 0;
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    CHECK(idx.time_unverified);
    /* A trusted time later raises the floor: an untrusted clock cannot go back behind it. */
    serve("site2");
    clock_trusted = true;
    clock_now = NOW + DAY;
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    CHECK(idx.floor_s == NOW + DAY);
    clock_trusted = false;
    clock_now = NOW;
    open_index();
    CHECK(idx.floor_s == NOW + DAY);
}

static void put_site(const char *path, const uint8_t *data, size_t len)
{
    char p[160];
    (void)snprintf(p, sizeof(p), "/site/%s", path);
    put_bytes(&site, p, data, len);
}

static void corrupt_site(const char *path, size_t at)
{
    char p[160];
    (void)snprintf(p, sizeof(p), "/site/%s", path);
    CHECK(giii_memfs_corrupt(&site_mem, p, at) == GIII_OK);
}

static void test_rejects_forged_huge_and_tampered(void)
{
    setup();
    uint8_t *evil;
    char p[256];
    (void)snprintf(p, sizeof(p), "%s/index/evil-timestamp.gix", GIII_FIXTURES);
    long n = read_host_file(p, &evil);
    put_site("timestamp.gix", evil, (size_t)n);
    free(evil);
    CHECK(giii_index_refresh(&idx) == GIII_ERR_CORRUPT);
    CHECK(!idx.have_ts);

    /* A 100 KB "timestamp" is cut off at its role maximum, not buffered. */
    static uint8_t huge[100000];
    memcpy(huge, "GIX1", 4);
    huge[4] = GIII_IDX_TIMESTAMP;
    put_site("timestamp.gix", huge, sizeof(huge));
    CHECK(giii_index_refresh(&idx) == GIII_ERR_OVERFLOW);
    giii_gix_t g;
    uint8_t hdr[12 + 80] = {'G', 'I', 'X', '1', GIII_IDX_TIMESTAMP, 1, 0, 0, 0xff, 0xff, 0x0f, 0};
    CHECK(giii_gix_open(hdr, sizeof(hdr), GIII_IDX_TIMESTAMP, &g) == GIII_ERR_OVERFLOW);

    /* A flipped byte in a shard: its hash no longer matches the snapshot. */
    serve("site1");
    corrupt_site("targets/apps-0.1.gix", 30);
    CHECK(giii_index_refresh(&idx) == GIII_ERR_CORRUPT);
    CHECK_CONTAINS(idx.why, "does not match the snapshot");

    /* A tampered archive is refused by the download, a torn one resumes. */
    serve("site1");
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    giii_idx_entry_t e;
    CHECK(giii_index_find(&idx, "dev.giiicon.samples.hello", NULL, &e) == GIII_OK);
    fetcher.fail_after = 100;
    int calls = 0;
    giii_idx_download_opts_t o = {.retries = 2};
    (void)calls;
    CHECK(giii_index_download(&idx, &e, &sd, "/staging/a.giii", &o) == GIII_OK);
    giii_fs_stat_t st;
    CHECK(sd.stat(sd.ctx, "/staging/a.giii", &st) == GIII_OK && st.size == e.length);
    volatile bool cancel = true;
    o.cancel = &cancel;
    CHECK(giii_index_download(&idx, &e, &sd, "/staging/b.giii", &o) == GIII_ERR_CANCELLED);
    char blob[96];
    (void)snprintf(blob, sizeof(blob), "%s", e.path);
    corrupt_site(blob, 10);
    CHECK(giii_index_download(&idx, &e, &sd, "/staging/c.giii", NULL) == GIII_ERR_CORRUPT);
    CHECK(sd.stat(sd.ctx, "/staging/c.giii", &st) != GIII_OK);
    CHECK(sd.stat(sd.ctx, "/staging/c.giii.part", &st) != GIII_OK);

    /* The package manager pins the index hash: a different archive under that entry is refused. */
    CHECK(load_fixture(&sd, "hello-signed.giii", "/staging/other.giii") > 0);
    giii_install_result_t res;
    CHECK(giii_index_install(&idx, &pm, &e, "/staging/other.giii", false, &res) == GIII_ERR_DENIED);
}

static void test_torn_cache_falls_back(void)
{
    setup();
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    /* lose one cached shard (power cut while writing it, flash error) */
    char path[160];
    char h[17];
    giii_hex(idx.snap.shards[0].sha, 8, h);
    (void)snprintf(path, sizeof(path), "/data/dev.giiicon.os/index/t-%s.%u.%s.gix",
                   idx.snap.shards[0].name, (unsigned)idx.snap.shards[0].version, h);
    CHECK(sys.unlink(sys.ctx, path) == GIII_OK);
    open_index();
    giii_idx_entry_t list[8];
    uint32_t n = 0, next = 0;
    CHECK(giii_index_list(&idx, -1, 0, list, 8, &n, &next) == GIII_OK && n == 2);
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    CHECK(giii_index_list(&idx, -1, 0, list, 8, &n, &next) == GIII_OK && n == 3);
    /* A corrupted stored timestamp: the device simply has no catalog until the next refresh. */
    CHECK(giii_memfs_corrupt(&sys_mem, "/data/dev.giiicon.os/index/timestamp.gix", 20) == GIII_OK);
    open_index();
    CHECK(!idx.have_ts && giii_index_list(&idx, -1, 0, list, 8, &n, &next) == GIII_ERR_UNAVAILABLE);
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    giii_index_deinit(&idx);
    giii_pkgmgr_deinit(&pm);
    giii_memfs_free(&sd_mem);
    giii_memfs_free(&sys_mem);
    giii_memfs_free(&site_mem);
    free(anchor);
}

/* One key listed twice for a role must not count twice toward its threshold. */
/* A copy of the same id from another publisher (USB) is replaced only with the owner's consent. */
static void test_replacing_another_publishers_copy_needs_consent(void)
{
    setup();
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    CHECK(get_and_install("dev.giiicon.samples.hello", "0.1.0") == GIII_OK);
    giii_pkgrec_t *rec = (giii_pkgrec_t *)giii_pkgmgr_find(&pm, "dev.giiicon.samples.hello");
    CHECK(rec != NULL);
    (void)snprintf(rec->key, sizeof(rec->key), "local:dev.giiicon.samples.hello"); /* as USB */
    serve("site2");                                                                /* 0.2.0 */
    clock_now = NOW + DAY;
    CHECK(giii_index_refresh(&idx) == GIII_OK);
    giii_idx_entry_t e;
    CHECK(giii_index_find(&idx, "dev.giiicon.samples.hello", "0.2.0", &e) == GIII_OK);
    CHECK(giii_index_download(&idx, &e, &sd, "/staging/dl.giii", NULL) == GIII_OK);
    giii_install_result_t res;
    CHECK(giii_index_install(&idx, &pm, &e, "/staging/dl.giii", false, &res) == GIII_ERR_DENIED);
    CHECK(strstr(idx.why, "another publisher") != NULL);
    CHECK(giii_index_install(&idx, &pm, &e, "/staging/dl.giii", true, &res) == GIII_OK);
    CHECK(res.replaced_publisher);
    rec = (giii_pkgrec_t *)giii_pkgmgr_find(&pm, "dev.giiicon.samples.hello");
    CHECK(rec != NULL && strcmp(rec->version, "0.2.0") == 0 && strcmp(rec->key, e.key) == 0);
}

static void test_root_rejects_a_key_listed_twice(void)
{
    uint8_t pub[32], h[32];
    memset(pub, 0x11, sizeof(pub));
    giii_sha256(pub, sizeof(pub), h);
    char kid[41], hexpub[65];
    (void)snprintf(kid, sizeof(kid), "ed25519:");
    for (int i = 0; i < 16; i++) {
        (void)snprintf(kid + 8 + i * 2, 3, "%02x", h[i]);
    }
    for (int i = 0; i < 32; i++) {
        (void)snprintf(hexpub + i * 2, 3, "%02x", pub[i]);
    }
    const char *targets[] = {"[\"%s\"],\"threshold\":1", "[\"%s\",\"%s\"],\"threshold\":2"};
    for (int dup = 0; dup < 2; dup++) {
        char role[128], doc[1024];
        (void)snprintf(role, sizeof(role), targets[dup], kid, kid);
        (void)snprintf(doc, sizeof(doc),
                       "{\"type\":\"root\",\"spec\":1,\"version\":1,\"expires\":%lld,"
                       "\"keys\":{\"%s\":\"%s\"},\"roles\":{"
                       "\"root\":{\"keys\":[\"%s\"],\"threshold\":1},"
                       "\"timestamp\":{\"keys\":[\"%s\"],\"threshold\":1},"
                       "\"snapshot\":{\"keys\":[\"%s\"],\"threshold\":1},"
                       "\"targets\":{\"keys\":%s}}}",
                       NOW + DAY, kid, hexpub, kid, kid, kid, role);
        giii_gix_t g = {.role = 1, .payload = (const uint8_t *)doc, .len = (uint32_t)strlen(doc)};
        giii_idx_root_t root;
        CHECK(giii_idx_root_parse(&g, &root) == (dup ? GIII_ERR_CORRUPT : GIII_OK));
    }
}

int main(void)
{
    RUN(test_fresh_device_installs_from_the_index);
    RUN(test_updates_revocation_rotation_and_persistence);
    RUN(test_rollback_expiry_and_clock);
    RUN(test_rejects_forged_huge_and_tampered);
    RUN(test_replacing_another_publishers_copy_needs_consent);
    RUN(test_torn_cache_falls_back);
    RUN(test_root_rejects_a_key_listed_twice);
    TEST_EXIT();
}
