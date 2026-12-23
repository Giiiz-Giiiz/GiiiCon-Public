#include "giii/storage/kv.h"
#include "giii/storage/memfs.h"
#include "giii_test.h"

static giii_memfs_t mem;
static giii_fs_t fs;
static giii_saves_t saves;

static void test_batched_commits(void)
{
    giii_memfs_init(&mem, &fs, 1u << 20);
    giii_saves_init(&saves, &fs, "/d", 2);
    giii_kv_t kv;
    CHECK(giii_kv_open(&kv, &saves, "kv", 60 * 1000000LL) == GIII_OK);
    int64_t now = 0;
    for (int tick = 0; tick < 1000; tick++) { /* pet hunger updated every tick */
        uint32_t hunger = (uint32_t)tick;
        CHECK(giii_kv_set(&kv, "pet.hunger", &hunger, sizeof(hunger)) == GIII_OK);
        now += 100000; /* 100 ms */
        CHECK(giii_kv_commit_if_due(&kv, now) == GIII_OK);
    }
    CHECK(kv.commits == 1); /* 100 s of ticks: one write after the 60 s interval */
    CHECK(giii_kv_commit(&kv, now) == GIII_OK); /* e.g. before suspend */
    CHECK(kv.commits == 2 && !kv.dirty);
    CHECK(giii_kv_commit(&kv, now) == GIII_OK && kv.commits == 2); /* clean: no write */
    giii_kv_close(&kv);

    CHECK(giii_kv_open(&kv, &saves, "kv", 0) == GIII_OK);
    uint32_t v = 0;
    uint16_t len = 0;
    CHECK(giii_kv_get(&kv, "pet.hunger", &v, sizeof(v), &len) == GIII_OK);
    CHECK(len == 4 && v == 999);
    CHECK(giii_kv_set(&kv, "Bad Key", &v, 4) == GIII_ERR_INVALID_ARG);
    CHECK(giii_kv_erase(&kv, "pet.hunger") == GIII_OK);
    CHECK(giii_kv_get(&kv, "pet.hunger", &v, sizeof(v), &len) == GIII_ERR_NOT_FOUND);
    giii_kv_close(&kv);
    giii_memfs_free(&mem);
}

static void test_corrupt_store_is_reported(void)
{
    giii_memfs_init(&mem, &fs, 1u << 20);
    giii_saves_init(&saves, &fs, "/d", 2);
    giii_save_write(&saves, "kv", GIII_KV_SCHEMA, "\x05\x00garbage", 9);
    giii_kv_t kv;
    CHECK(giii_kv_open(&kv, &saves, "kv", 0) == GIII_ERR_CORRUPT);
    giii_save_write(&saves, "kv", GIII_KV_SCHEMA + 1, "\x00\x00", 2);
    CHECK(giii_kv_open(&kv, &saves, "kv", 0) == GIII_ERR_INCOMPATIBLE);
    giii_memfs_free(&mem);
}

int main(void)
{
    RUN(test_batched_commits);
    RUN(test_corrupt_store_is_reported);
    TEST_EXIT();
}
