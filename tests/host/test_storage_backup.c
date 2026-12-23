#include "giii/storage/backup.h"
#include "giii/storage/memfs.h"
#include "giii_test.h"

static giii_memfs_t mem;
static giii_fs_t fs;

static void put(const char *path, const char *text)
{
    char dir[128];
    snprintf(dir, sizeof(dir), "%s", path);
    *strrchr(dir, '/') = '\0';
    giii_fs_mkdirs(&fs, dir);
    int fd = fs.open(fs.ctx, path, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
    giii_fs_write_all(&fs, fd, text, strlen(text));
    fs.sync(fs.ctx, fd);
    fs.close(fs.ctx, fd);
}

static bool has(const char *path, const char *text)
{
    char buf[64] = {0};
    int fd = fs.open(fs.ctx, path, GIII_FS_READ);
    if (fd < 0) {
        return false;
    }
    long n = fs.read(fs.ctx, fd, buf, sizeof(buf) - 1);
    fs.close(fs.ctx, fd);
    return n == (long)strlen(text) && memcmp(buf, text, strlen(text)) == 0;
}

static int listed;
static void on_entry(void *ctx, const char *rel, uint32_t size)
{
    (void)ctx;
    (void)rel;
    (void)size;
    listed++;
}

static void setup(void)
{
    giii_memfs_free(&mem);
    giii_memfs_init(&mem, &fs, 1u << 20);
    put("/data/dev.t.pet/.saves/pet.00000001.sav", "pet-v1");
    put("/data/dev.t.pet/photo/a.bin", "AAAA");
    giii_fs_mkdirs(&fs, "/backup");
}

static void test_backup_inspect_restore(void)
{
    setup();
    giii_backup_info_t info;
    CHECK(giii_backup_create(&fs, "dev.t.pet", "alice", "/backup/pet.gbk", &info) == GIII_OK);
    CHECK(info.entries == 2 && info.bytes == 10);
    listed = 0;
    CHECK(giii_backup_inspect(&fs, "/backup/pet.gbk", &info, on_entry, NULL) == GIII_OK);
    CHECK(listed == 2 && strcmp(info.publisher, "alice") == 0);

    put("/data/dev.t.pet/.saves/pet.00000001.sav", "pet-broken");
    put("/data/dev.t.pet/new.txt", "created after backup");
    CHECK(giii_backup_restore(&fs, "/backup/pet.gbk", "dev.t.pet", "alice",
                              GIII_RESTORE_SAME_PUBLISHER, &info) == GIII_OK);
    CHECK(has("/data/dev.t.pet/.saves/pet.00000001.sav", "pet-v1"));
    CHECK(has("/data/dev.t.pet/photo/a.bin", "AAAA"));
    giii_fs_stat_t st;
    CHECK(fs.stat(fs.ctx, "/data/dev.t.pet/new.txt", &st) == GIII_ERR_NOT_FOUND);
    CHECK(fs.stat(fs.ctx, "/data/dev.t.pet.old", &st) == GIII_ERR_NOT_FOUND);
}

static void test_publisher_change_needs_confirmation(void)
{
    setup();
    giii_backup_create(&fs, "dev.t.pet", "alice", "/backup/pet.gbk", NULL);
    CHECK(giii_backup_restore(&fs, "/backup/pet.gbk", "dev.t.pet", "mallory",
                              GIII_RESTORE_SAME_PUBLISHER, NULL) == GIII_ERR_DENIED);
    CHECK(giii_backup_restore(&fs, "/backup/pet.gbk", "dev.t.pet", "mallory",
                              GIII_RESTORE_ALLOW_PUBLISHER_CHANGE, NULL) == GIII_OK);
    CHECK(giii_backup_restore(&fs, "/backup/pet.gbk", "dev.t.other", "alice",
                              GIII_RESTORE_SAME_PUBLISHER, NULL) == GIII_ERR_INVALID_ARG);
}

static void test_corrupt_backup_changes_nothing(void)
{
    setup();
    giii_backup_create(&fs, "dev.t.pet", "alice", "/backup/pet.gbk", NULL);
    put("/data/dev.t.pet/.saves/pet.00000001.sav", "current");
    giii_memfs_corrupt(&mem, "/backup/pet.gbk", 30);
    CHECK(giii_backup_restore(&fs, "/backup/pet.gbk", "dev.t.pet", "alice",
                              GIII_RESTORE_SAME_PUBLISHER, NULL) == GIII_ERR_CORRUPT);
    CHECK(has("/data/dev.t.pet/.saves/pet.00000001.sav", "current"));
}

static void test_interrupted_restore_is_repaired(void)
{
    /* Power cut at every operation of the restore: data is old or new, never mixed/missing. */
    int saw_old = 0, saw_new = 0;
    for (long cut = 0; cut < 40; cut++) {
        setup();
        giii_backup_create(&fs, "dev.t.pet", "alice", "/backup/pet.gbk", NULL);
        put("/data/dev.t.pet/.saves/pet.00000001.sav", "current");
        mem.fail_after_ops = mem.ops + cut;
        giii_err_t err = giii_backup_restore(&fs, "/backup/pet.gbk", "dev.t.pet", "alice",
                                             GIII_RESTORE_SAME_PUBLISHER, NULL);
        giii_memfs_power_cycle(&mem);
        CHECK(giii_backup_reconcile(&fs) == GIII_OK);
        bool old = has("/data/dev.t.pet/.saves/pet.00000001.sav", "current");
        bool restored = has("/data/dev.t.pet/.saves/pet.00000001.sav", "pet-v1") &&
                        has("/data/dev.t.pet/photo/a.bin", "AAAA");
        CHECK(old || restored);
        saw_old += old;
        saw_new += restored;
        if (err == GIII_OK) {
            CHECK(restored);
        }
    }
    CHECK(saw_old > 0 && saw_new > 0);
}

int main(void)
{
    RUN(test_backup_inspect_restore);
    RUN(test_publisher_change_needs_confirmation);
    RUN(test_corrupt_backup_changes_nothing);
    RUN(test_interrupted_restore_is_repaired);
    giii_memfs_free(&mem);
    TEST_EXIT();
}
