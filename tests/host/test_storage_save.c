/* Save slots under injected power cuts, I/O errors and media corruption. */
#include "giii/storage/memfs.h"
#include "giii/storage/save.h"
#include "giii_test.h"

static giii_memfs_t mem;
static giii_fs_t fs;
static giii_saves_t saves;

static void setup(void)
{
    giii_memfs_free(&mem);
    giii_memfs_init(&mem, &fs, 1u << 20);
    CHECK(giii_saves_init(&saves, &fs, "/data/dev.t.app/.saves", 3) == GIII_OK);
}

static void payload(char *buf, size_t n, int version)
{
    for (size_t i = 0; i < n; i++) {
        buf[i] = (char)('a' + (version + (int)i) % 26);
    }
}

static void test_roundtrip_and_generations(void)
{
    setup();
    char in[100], out[100];
    giii_save_info_t info;
    CHECK(giii_save_read(&saves, "slot1", out, sizeof(out), &info) == GIII_ERR_NOT_FOUND);
    for (int v = 1; v <= 5; v++) {
        payload(in, sizeof(in), v);
        CHECK(giii_save_write(&saves, "slot1", 7, in, sizeof(in)) == GIII_OK);
    }
    CHECK(giii_save_read(&saves, "slot1", out, sizeof(out), &info) == GIII_OK);
    CHECK(info.generation == 5 && info.schema == 7 && info.length == 100 && !info.fell_back);
    CHECK(memcmp(in, out, sizeof(in)) == 0);
    uint32_t gens[8];
    CHECK(giii_save_generations(&saves, "slot1", gens, 8) == 3); /* keep = 3 */
    CHECK(gens[0] == 5 && gens[2] == 3);
    CHECK(giii_save_read_generation(&saves, "slot1", 4, out, sizeof(out), &info) == GIII_OK);
    payload(in, sizeof(in), 4);
    CHECK(memcmp(in, out, sizeof(in)) == 0);
    CHECK(giii_save_read(&saves, "slot1", out, 10, &info) == GIII_ERR_OVERFLOW);
    CHECK(info.length == 100);
    CHECK(giii_save_write(&saves, "../x", 1, in, 1) == GIII_ERR_INVALID_ARG);
}

/*
 * The core guarantee: a power cut at ANY operation of a save leaves either the
 * old generation or the new one readable — never a corrupt save reported valid.
 */
static void test_power_cut_at_every_operation(void)
{
    char v1[300], v2[300], out[300];
    payload(v1, sizeof(v1), 1);
    payload(v2, sizeof(v2), 2);
    setup();
    CHECK(giii_save_write(&saves, "pet", 1, v1, sizeof(v1)) == GIII_OK);
    long base = mem.ops;
    CHECK(giii_save_write(&saves, "pet", 1, v2, sizeof(v2)) == GIII_OK);
    long ops_per_save = mem.ops - base;
    CHECK(ops_per_save >= 3);

    int saw_old = 0, saw_new = 0, saw_torn_removed = 0;
    for (long cut = 0; cut <= ops_per_save + 1; cut++) {
        for (int lose = 0; lose <= 1; lose++) {
            setup();
            mem.lose_unsynced = lose;
            CHECK(giii_save_write(&saves, "pet", 1, v1, sizeof(v1)) == GIII_OK);
            mem.fail_after_ops = mem.ops + cut;
            giii_err_t werr = giii_save_write(&saves, "pet", 1, v2, sizeof(v2));
            giii_memfs_power_cycle(&mem);
            giii_save_reconcile_t rep;
            CHECK(giii_save_reconcile(&saves, &rep) == GIII_OK);
            giii_save_info_t info;
            giii_err_t rerr = giii_save_read(&saves, "pet", out, sizeof(out), &info);
            CHECK(rerr == GIII_OK);
            bool is_v1 = memcmp(out, v1, sizeof(v1)) == 0;
            bool is_v2 = memcmp(out, v2, sizeof(v2)) == 0;
            CHECK(is_v1 || is_v2);
            saw_old += is_v1;
            saw_new += is_v2;
            saw_torn_removed += rep.removed_torn;
            if (werr == GIII_OK) {
                CHECK(is_v2); /* a reported success must be durable */
            }
            /* After repair, writing again works and is the newest. */
            CHECK(giii_save_write(&saves, "pet", 1, v1, sizeof(v1)) == GIII_OK);
            CHECK(giii_save_read(&saves, "pet", out, sizeof(out), &info) == GIII_OK &&
                  memcmp(out, v1, sizeof(v1)) == 0);
        }
    }
    /* The sweep really exercised both outcomes and the repair path. */
    fprintf(stderr, "ops/save=%ld old=%d new=%d torn_removed=%d\n", ops_per_save, saw_old, saw_new,
            saw_torn_removed);
    CHECK(saw_old > 0 && saw_new > 0 && saw_torn_removed > 0);
}

static void test_transient_io_error_keeps_old(void)
{
    char v1[64], v2[64], out[64];
    payload(v1, sizeof(v1), 1);
    payload(v2, sizeof(v2), 2);
    for (long k = 0; k < 6; k++) {
        setup();
        giii_save_write(&saves, "s", 1, v1, sizeof(v1));
        mem.io_error_only = true;
        mem.fail_after_ops = mem.ops + k;
        giii_err_t err = giii_save_write(&saves, "s", 1, v2, sizeof(v2));
        giii_save_info_t info;
        CHECK(giii_save_read(&saves, "s", out, sizeof(out), &info) == GIII_OK);
        CHECK(memcmp(out, err == GIII_OK ? v2 : v1, sizeof(out)) == 0);
    }
}

static void test_media_corruption_falls_back_then_quarantines(void)
{
    setup();
    char v1[64], v2[64], out[64];
    payload(v1, sizeof(v1), 1);
    payload(v2, sizeof(v2), 2);
    giii_save_write(&saves, "s", 3, v1, sizeof(v1));
    giii_save_write(&saves, "s", 3, v2, sizeof(v2));
    CHECK(giii_memfs_corrupt(&mem, "/data/dev.t.app/.saves/s.00000002.sav", 40) == GIII_OK);
    giii_save_info_t info;
    CHECK(giii_save_read(&saves, "s", out, sizeof(out), &info) == GIII_OK);
    CHECK(info.fell_back && info.generation == 1 && memcmp(out, v1, sizeof(v1)) == 0);
    giii_save_reconcile_t rep;
    CHECK(giii_save_reconcile(&saves, &rep) == GIII_OK);
    CHECK(rep.quarantined == 1);
    giii_fs_stat_t st;
    CHECK(fs.stat(fs.ctx, "/data/dev.t.app/.saves/s.00000002.bad", &st) == GIII_OK);
    /* Generation numbers are never reused, even after quarantine. */
    giii_save_write(&saves, "s", 3, v2, sizeof(v2));
    CHECK(giii_save_read(&saves, "s", out, sizeof(out), &info) == GIII_OK && info.generation == 3);
}

static void test_all_corrupt_is_explicit_recovery_request(void)
{
    setup();
    char v[64], out[64];
    payload(v, sizeof(v), 1);
    giii_save_write(&saves, "s", 1, v, sizeof(v));
    giii_memfs_corrupt(&mem, "/data/dev.t.app/.saves/s.00000001.sav", 50);
    giii_save_info_t info;
    CHECK(giii_save_read(&saves, "s", out, sizeof(out), &info) == GIII_ERR_CORRUPT);
    giii_memfs_corrupt(&mem, "/data/dev.t.app/.saves/s.00000001.sav", 50);
    giii_memfs_corrupt(&mem, "/data/dev.t.app/.saves/s.00000001.sav", 2); /* header */
    CHECK(giii_save_read(&saves, "s", out, sizeof(out), &info) == GIII_ERR_CORRUPT);
}

static void test_no_space_refused_before_writing(void)
{
    giii_memfs_free(&mem);
    giii_memfs_init(&mem, &fs, 200);
    giii_saves_init(&saves, &fs, "/d", 2);
    char big[150] = {0}, out[150];
    CHECK(giii_save_write(&saves, "s", 1, big, 100) == GIII_OK);
    CHECK(giii_save_write(&saves, "s", 1, big, 150) == GIII_ERR_NO_SPACE);
    giii_save_info_t info;
    CHECK(giii_save_read(&saves, "s", out, sizeof(out), &info) == GIII_OK && info.length == 100);
}

typedef struct {
    int calls;
    bool fail;
} mig_t;

static giii_err_t migrate(void *ctx, uint32_t from, const void *in, uint32_t in_len, void *out,
                          uint32_t cap, uint32_t *out_len)
{
    mig_t *m = ctx;
    m->calls++;
    if (m->fail || from != 1 || in_len + 1 > cap) {
        return GIII_ERR_CORRUPT;
    }
    memcpy(out, in, in_len);
    ((char *)out)[in_len] = '!'; /* schema 2 appends a field */
    *out_len = in_len + 1;
    return GIII_OK;
}

static void test_migration_keeps_old_generation(void)
{
    setup();
    char a[64], b[64], out[64];
    giii_save_write(&saves, "s", 1, "pet", 3);
    mig_t m = {.fail = true};
    CHECK(giii_save_migrate(&saves, "s", 2, migrate, &m, a, b, sizeof(a)) == GIII_ERR_CORRUPT);
    giii_save_info_t info;
    CHECK(giii_save_read(&saves, "s", out, sizeof(out), &info) == GIII_OK && info.schema == 1);
    m.fail = false;
    CHECK(giii_save_migrate(&saves, "s", 2, migrate, &m, a, b, sizeof(a)) == GIII_OK);
    CHECK(giii_save_read(&saves, "s", out, sizeof(out), &info) == GIII_OK);
    CHECK(info.schema == 2 && info.length == 4 && memcmp(out, "pet!", 4) == 0);
    /* Rollback after the update misbehaves: the schema-1 generation is still there. */
    CHECK(giii_save_read_generation(&saves, "s", 1, out, sizeof(out), &info) == GIII_OK);
    CHECK(info.schema == 1);
    /* An older app version must not "migrate" a newer save. */
    CHECK(giii_save_migrate(&saves, "s", 1, migrate, &m, a, b, sizeof(a)) == GIII_ERR_INCOMPATIBLE);
}

int main(void)
{
    RUN(test_roundtrip_and_generations);
    RUN(test_power_cut_at_every_operation);
    RUN(test_transient_io_error_keeps_old);
    RUN(test_media_corruption_falls_back_then_quarantines);
    RUN(test_all_corrupt_is_explicit_recovery_request);
    RUN(test_no_space_refused_before_writing);
    RUN(test_migration_keeps_old_generation);
    giii_memfs_free(&mem);
    TEST_EXIT();
}
