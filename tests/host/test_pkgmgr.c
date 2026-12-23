#include "giii/pkg/pkgmgr.h"
#include "giii_test.h"
#include "pkg_helpers.h"

static giii_memfs_t sd_mem, sys_mem;
static giii_fs_t sd, sys;
static giii_pkgmgr_t pm;
#define ID "dev.giiicon.tests.hello"

static giii_feature_status_t features(void *ctx, const char *f)
{
    (void)ctx;
    return strcmp(f, "gps") == 0 ? GIII_FEATURE_UNSUPPORTED : GIII_FEATURE_SUPPORTED;
}

static bool runtimes(void *ctx, const char *rt)
{
    (void)ctx;
    return strcmp(rt, "native-builtin") == 0;
}

static void boot(void)
{
    giii_pkgmgr_deinit(&pm);
    CHECK(giii_pkgmgr_init(&pm, &sd, &sys, "/data/dev.giiicon.os/pkgdb") == GIII_OK);
    pm.feature_query = features;
    pm.runtime_available = runtimes;
    CHECK(giii_pkgmgr_reconcile(&pm, NULL) == GIII_OK);
}

static void setup(void)
{
    giii_memfs_free(&sd_mem);
    giii_memfs_free(&sys_mem);
    giii_memfs_init(&sd_mem, &sd, 8u << 20);
    giii_memfs_init(&sys_mem, &sys, 1u << 20);
    giii_pkgmgr_deinit(&pm);
    memset(&pm, 0, sizeof(pm));
    boot();
    const char *all[] = {"hello-unsigned.giii",         "hello-signed.giii",
                         "hello-v2-signed.giii",        "hello-otherkey.giii",
                         "hello-needs-sdk9.giii",       "hello-needs-gps.giii",
                         "theme-signed.giii",           "profile-needs-theme.giii",
                         "hello-feature-mismatch.giii", "hello-sdk-pinned.giii"};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        char dest[96];
        snprintf(dest, sizeof(dest), "/usb/%s", all[i]);
        CHECK(load_fixture(&sd, all[i], dest) > 0);
    }
}

static giii_err_t install(const char *name, giii_install_opts_t opts, giii_install_result_t *res)
{
    char path[96];
    snprintf(path, sizeof(path), "/usb/%s", name);
    giii_err_t err = giii_pkgmgr_install(&pm, path, &opts, res);
    if (err != GIII_OK) {
        fprintf(stderr, "  install %s: %s (%s)\n", name, giii_err_name(err), res->why);
    }
    return err;
}

static const giii_install_opts_t USB = {.origin = GIII_ORIGIN_LOCAL};

static void test_install_update_rollback(void)
{
    setup();
    giii_install_result_t r;
    CHECK(install("hello-signed.giii", USB, &r) == GIII_OK);
    const giii_pkgrec_t *rec = giii_pkgmgr_find(&pm, ID);
    CHECK(rec && strcmp(rec->version, "0.1.0") == 0 && rec->origin == GIII_ORIGIN_SIGNED_USB);
    CHECK(strncmp(rec->key, "ed25519:", 8) == 0);
    char why[160];
    CHECK(giii_pkgmgr_verify(&pm, ID, why, sizeof(why)) == GIII_OK);
    CHECK(install("hello-signed.giii", USB, &r) == GIII_ERR_EXISTS);
    CHECK(install("hello-v2-signed.giii", USB, &r) == GIII_OK && r.updated);
    rec = giii_pkgmgr_find(&pm, ID);
    CHECK(strcmp(rec->version, "0.2.0") == 0 && strcmp(rec->prev_version, "0.1.0") == 0);
    CHECK(giii_pkgmgr_verify(&pm, ID, why, sizeof(why)) == GIII_OK);
    CHECK(giii_pkgmgr_rollback(&pm, ID) == GIII_OK);
    rec = giii_pkgmgr_find(&pm, ID);
    CHECK(strcmp(rec->version, "0.1.0") == 0);
    CHECK(giii_pkgmgr_verify(&pm, ID, why, sizeof(why)) == GIII_OK);
    /* The DB survives a reboot. */
    boot();
    CHECK(strcmp(giii_pkgmgr_find(&pm, ID)->version, "0.1.0") == 0);
    giii_launch_info_t li;
    CHECK(giii_pkgmgr_launch_info(&pm, ID, &li, why, sizeof(why)) == GIII_OK);
    CHECK(strcmp(li.desc.runtime, "native-builtin") == 0 && li.desc.mem_min == 4096);
    CHECK(li.desc.permissions == GIII_PERM_BLUETOOTH && li.desc.origin == GIII_ORIGIN_SIGNED_USB);
    CHECK(strcmp(li.desc.required_features[0], "display") == 0 && li.features[1] == NULL);
}

static void test_other_publisher_needs_owner_confirmation(void)
{
    setup();
    giii_install_result_t r;
    CHECK(install("hello-signed.giii", USB, &r) == GIII_OK);
    put_bytes(&sd, "/data/" ID "/.saves/pet.00000001.sav", (const uint8_t *)"mine", 4);
    CHECK(install("hello-otherkey.giii", USB, &r) == GIII_ERR_DENIED);
    CHECK_CONTAINS(r.why, "another publisher");
    CHECK(install("hello-unsigned.giii", USB, &r) == GIII_ERR_DENIED); /* local build, same id */
    giii_install_opts_t confirmed = USB;
    confirmed.allow_publisher_change = true;
    CHECK(install("hello-otherkey.giii", confirmed, &r) == GIII_OK && r.replaced_publisher);
    giii_fs_stat_t st;
    /* The new author does not get the old author's data; it is kept aside for the owner. */
    CHECK(sd.stat(sd.ctx, "/data/" ID, &st) == GIII_ERR_NOT_FOUND);
    CHECK(sd.stat(sd.ctx, "/backup/" ID ".replaced/.saves/pet.00000001.sav", &st) == GIII_OK);
}

static void test_compatibility_explained_before_install(void)
{
    setup();
    giii_install_result_t r;
    CHECK(install("hello-feature-mismatch.giii", USB, &r) == GIII_ERR_INCOMPATIBLE);
    CHECK_CONTAINS(r.why, "unsupported SDK feature revision mic@2");
    CHECK(giii_pkgmgr_find(&pm, ID) == NULL);
    CHECK(install("hello-sdk-pinned.giii", USB, &r) == GIII_ERR_INCOMPATIBLE);
    CHECK_CONTAINS(r.why, "exact Experimental SDK");
    CHECK(giii_pkgmgr_find(&pm, ID) == NULL);
    CHECK(install("hello-needs-sdk9.giii", USB, &r) == GIII_ERR_INCOMPATIBLE);
    CHECK_CONTAINS(r.why, "needs SDK 9.0.0");
    CHECK(install("hello-needs-gps.giii", USB, &r) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(r.why, "requires gps");
    CHECK(giii_pkgmgr_find(&pm, ID) == NULL);
    giii_pkg_reconcile_t rep;
    CHECK(giii_pkgmgr_reconcile(&pm, &rep) == GIII_OK && rep.orphan_dirs == 0);
}

static void test_dependencies_and_removal(void)
{
    setup();
    giii_install_result_t r;
    CHECK(install("profile-needs-theme.giii", USB, &r) == GIII_ERR_NOT_FOUND);
    CHECK_CONTAINS(r.why, "never downloaded automatically");
    CHECK(install("theme-signed.giii", USB, &r) == GIII_OK);
    CHECK(install("profile-needs-theme.giii", USB, &r) == GIII_OK);
    char why[128];
    CHECK(giii_pkgmgr_uninstall(&pm, "dev.giiicon.tests.retro", false, why, sizeof(why)) ==
          GIII_ERR_BUSY);
    CHECK_CONTAINS(why, "needed by dev.giiicon.tests.night");
    giii_launch_info_t li;
    CHECK(giii_pkgmgr_launch_info(&pm, "dev.giiicon.tests.retro", &li, why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG); /* a theme is not launched */
    CHECK(giii_pkgmgr_uninstall(&pm, "dev.giiicon.tests.night", false, why, sizeof(why)) ==
          GIII_OK);
    CHECK(giii_pkgmgr_uninstall(&pm, "dev.giiicon.tests.retro", false, why, sizeof(why)) ==
          GIII_OK);
    giii_fs_stat_t st;
    CHECK(sd.stat(sd.ctx, "/packages/dev.giiicon.tests.retro", &st) == GIII_ERR_NOT_FOUND);
}

static void test_official_pin_and_signature_required(void)
{
    setup();
    giii_install_result_t r;
    uint8_t wrong[32] = {0};
    giii_install_opts_t off = {.origin = GIII_ORIGIN_OFFICIAL, .expected_sha256 = wrong};
    CHECK(install("hello-signed.giii", off, &r) == GIII_ERR_DENIED);
    CHECK_CONTAINS(r.why, "official index");
    off.expected_sha256 = NULL;
    CHECK(install("hello-unsigned.giii", off, &r) == GIII_ERR_DENIED);
    CHECK(install("hello-unsigned.giii", USB, &r) == GIII_OK);
    CHECK(strcmp(giii_pkgmgr_find(&pm, ID)->key, "local:" ID) == 0);
    CHECK(giii_pkgmgr_find(&pm, ID)->origin == GIII_ORIGIN_LOCAL);
}

static void test_tampering_on_the_card_is_detected(void)
{
    setup();
    giii_install_result_t r;
    CHECK(install("hello-signed.giii", USB, &r) == GIII_OK);
    const giii_pkgrec_t *rec = giii_pkgmgr_find(&pm, ID);
    char path[128], why[160];
    snprintf(path, sizeof(path), "/packages/%s/%s/bin/app.bin", ID, rec->dir);
    giii_memfs_corrupt(&sd_mem, path, 5);
    giii_launch_info_t li;
    CHECK(giii_pkgmgr_launch_info(&pm, ID, &li, why, sizeof(why)) == GIII_ERR_CORRUPT);
    giii_memfs_corrupt(&sd_mem, path, 5); /* undo */
    CHECK(giii_pkgmgr_verify(&pm, ID, why, sizeof(why)) == GIII_OK);
    snprintf(path, sizeof(path), "/packages/%s/%s.seal", ID, rec->dir);
    giii_memfs_corrupt(&sd_mem, path, 40); /* rewrite the metadata, e.g. add a permission */
    CHECK(giii_pkgmgr_verify(&pm, ID, why, sizeof(why)) == GIII_ERR_CORRUPT);
    CHECK_CONTAINS(why, "metadata was modified");
}

static int count_dirs_cb(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    (void)name;
    (void)size;
    *(int *)ctx += is_dir;
    return 0;
}

/* Power cut at every operation of an update (both media): old or new, never mixed. */
static void test_power_cut_during_update(void)
{
    int saw_old = 0, saw_new = 0;
    for (long cut = 0; cut < 120; cut++) {
        for (int which = 0; which < 2; which++) {
            setup();
            giii_install_result_t r;
            CHECK(install("hello-signed.giii", USB, &r) == GIII_OK);
            giii_memfs_t *victim = which ? &sys_mem : &sd_mem;
            victim->fail_after_ops = victim->ops + cut;
            char path[64] = "/usb/hello-v2-signed.giii";
            giii_install_opts_t o = USB;
            giii_err_t err = giii_pkgmgr_install(&pm, path, &o, &r);
            giii_memfs_power_cycle(&sd_mem);
            giii_memfs_power_cycle(&sys_mem);
            boot();
            const giii_pkgrec_t *rec = giii_pkgmgr_find(&pm, ID);
            CHECK(rec != NULL);
            if (rec == NULL) {
                continue;
            }
            char why[160];
            CHECK(giii_pkgmgr_verify(&pm, ID, why, sizeof(why)) == GIII_OK);
            bool is_new = strcmp(rec->version, "0.2.0") == 0;
            saw_new += is_new;
            saw_old += !is_new;
            if (err == GIII_OK) {
                CHECK(is_new);
            }
            int dirs = 0;
            sd.list(sd.ctx, "/packages/" ID, count_dirs_cb, &dirs);
            CHECK(dirs == (rec->prev_dir[0] ? 2 : 1)); /* nothing orphaned */
        }
    }
    CHECK(saw_old > 0 && saw_new > 0);
}

int main(void)
{
    RUN(test_install_update_rollback);
    RUN(test_other_publisher_needs_owner_confirmation);
    RUN(test_compatibility_explained_before_install);
    RUN(test_dependencies_and_removal);
    RUN(test_official_pin_and_signature_required);
    RUN(test_tampering_on_the_card_is_detected);
    RUN(test_power_cut_during_update);
    giii_pkgmgr_deinit(&pm);
    giii_memfs_free(&sd_mem);
    giii_memfs_free(&sys_mem);
    TEST_EXIT();
}
