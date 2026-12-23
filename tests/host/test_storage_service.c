#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii/storage/memfs.h"
#include "giii/storage/service.h"
#include "giii_test.h"

static giii_platform_fake_t fake;
static giii_platform_t platform;
static giii_supervisor_t sup;
static giii_app_instance_t apps[4];
static giii_storage_t st;
static giii_storage_usage_t usage[4];
static giii_memfs_t mem;
static giii_fs_t fs;
static int storage_events[4];

static giii_err_t rt_create(void *ctx, giii_app_instance_t *inst, void **state)
{
    (void)ctx;
    *state = inst;
    return GIII_OK;
}

static giii_err_t rt_deliver(void *ctx, giii_app_instance_t *inst, void *state,
                             const giii_event_t *ev)
{
    (void)ctx;
    (void)state;
    if (ev->type == GIII_EVT_STORAGE_CHANGED) {
        storage_events[inst->id]++;
    }
    return GIII_OK;
}

static const giii_runtime_t rt = {.name = "t", .create = rt_create, .deliver = rt_deliver};
static const giii_app_desc_t app_a = {.id = "dev.t.a", .sdk_min = GIII_SDK_VERSION, .runtime = "t"};
static const giii_app_desc_t app_b = {.id = "dev.t.b", .sdk_min = GIII_SDK_VERSION, .runtime = "t"};
static giii_owner_t a, b;

static void setup(void)
{
    giii_platform_fake_init(&fake, &platform);
    giii_supervisor_config_t cfg = {.platform = &platform, .max_apps = 4, .mem_pool_bytes = 1000};
    giii_sup_init(&sup, &cfg, apps);
    giii_sup_add_runtime(&sup, &rt);
    giii_memfs_free(&mem);
    giii_memfs_init(&mem, &fs, 1u << 20);
    CHECK(giii_storage_init(&st, &sup, usage, 0) == GIII_OK);
    char why[64];
    giii_sup_launch(&sup, &app_a, true, &a, why, sizeof(why));
    giii_sup_launch(&sup, &app_b, false, &b, why, sizeof(why));
    memset(storage_events, 0, sizeof(storage_events));
    CHECK(giii_storage_mount(&st, &fs, NULL) == GIII_OK);
}

static void test_private_data_and_isolation(void)
{
    setup();
    giii_handle_t h;
    CHECK(giii_storage_open(&st, a, GIII_AREA_DATA, "notes/n.txt", GIII_FS_WRITE | GIII_FS_CREATE,
                            &h) == GIII_OK);
    CHECK(giii_storage_write(&st, a, h, "hi", 2) == 2);
    CHECK(giii_storage_write(&st, b, h, "x", 1) == GIII_ERR_STALE_HANDLE); /* not b's handle */
    CHECK(giii_storage_close(&st, a, h) == GIII_OK);
    giii_fs_stat_t s;
    CHECK(fs.stat(fs.ctx, "/data/dev.t.a/notes/n.txt", &s) == GIII_OK && s.size == 2);
    /* b names the same relative path and gets its own file, never a's. */
    CHECK(giii_storage_open(&st, b, GIII_AREA_DATA, "notes/n.txt", GIII_FS_READ, &h) ==
          GIII_ERR_NOT_FOUND);
    CHECK(giii_storage_open(&st, b, GIII_AREA_DATA, "../dev.t.a/notes/n.txt", GIII_FS_READ, &h) ==
          GIII_ERR_INVALID_ARG);
    CHECK(giii_storage_open(&st, b, GIII_AREA_MEDIA, "x.jpg", GIII_FS_READ, &h) == GIII_ERR_DENIED);
    CHECK(giii_storage_open(&st, a, GIII_AREA_PACKAGES, "main.wasm", GIII_FS_WRITE, &h) ==
          GIII_ERR_DENIED);
}

static void test_quota(void)
{
    setup();
    giii_storage_set_quota(&st, a, 10);
    giii_handle_t h;
    giii_storage_open(&st, a, GIII_AREA_DATA, "f", GIII_FS_WRITE | GIII_FS_CREATE, &h);
    CHECK(giii_storage_write(&st, a, h, "12345678", 8) == 8);
    CHECK(giii_storage_write(&st, a, h, "123", 3) == GIII_ERR_QUOTA);
    uint64_t used, quota, free_b;
    CHECK(giii_storage_usage(&st, a, &used, &quota, &free_b) == GIII_OK);
    CHECK(used == 8 && quota == 10 && free_b > 0);
    giii_storage_close(&st, a, h);
    /* Truncating gives the space back. */
    giii_storage_open(&st, a, GIII_AREA_DATA, "f", GIII_FS_WRITE | GIII_FS_TRUNCATE, &h);
    CHECK(giii_storage_write(&st, a, h, "123456789", 9) == 9);
}

static void test_card_removal(void)
{
    setup();
    giii_sup_tick(&sup);
    giii_handle_t h;
    giii_storage_open(&st, a, GIII_AREA_DATA, "f", GIII_FS_WRITE | GIII_FS_CREATE, &h);
    giii_storage_unmount(&st);
    giii_sup_tick(&sup);
    CHECK(storage_events[a] == 2 && storage_events[b] == 2); /* mounted, then removed */
    CHECK(giii_storage_write(&st, a, h, "x", 1) == GIII_ERR_UNAVAILABLE);
    giii_handle_t h2;
    CHECK(giii_storage_open(&st, a, GIII_AREA_DATA, "f", GIII_FS_READ, &h2) ==
          GIII_ERR_UNAVAILABLE);
    CHECK(giii_storage_mount(&st, &fs, NULL) == GIII_OK);
    CHECK(giii_storage_write(&st, a, h, "x", 1) == GIII_ERR_UNAVAILABLE); /* stale epoch */
    CHECK(giii_storage_close(&st, a, h) == GIII_OK);
}

static void test_owner_exit_closes_files(void)
{
    setup();
    giii_handle_t h;
    giii_storage_open(&st, a, GIII_AREA_DATA, "f", GIII_FS_WRITE | GIII_FS_CREATE, &h);
    giii_storage_open(&st, a, GIII_AREA_CACHE, "c", GIII_FS_WRITE | GIII_FS_CREATE, &h);
    uint16_t before = sup.handles.used;
    giii_sup_fault(&sup, a, GIII_ERR_CORRUPT);
    CHECK(sup.handles.used == before - 2);
    for (int i = 0; i < GIII_STORAGE_MAX_FILES; i++) {
        CHECK(!st.files[i].used);
    }
}

static void test_saves_through_service(void)
{
    setup();
    giii_saves_t sv;
    CHECK(giii_storage_saves(&st, a, &sv) == GIII_OK);
    CHECK(giii_save_write(&sv, "slot1", 1, "abc", 3) == GIII_OK);
    giii_fs_stat_t s;
    CHECK(fs.stat(fs.ctx, "/data/dev.t.a/.saves/slot1.00000001.sav", &s) == GIII_OK);
}

static void test_media_grant_and_readonly(void)
{
    setup();
    int fd = fs.open(fs.ctx, "/media/photo.bmp", GIII_FS_WRITE | GIII_FS_CREATE);
    CHECK(fd >= 0);
    CHECK(fs.write(fs.ctx, fd, "BMP", 3) == 3);
    CHECK(fs.close(fs.ctx, fd) == GIII_OK);
    giii_handle_t h;
    CHECK(giii_storage_grant_media(&st, a, "PHOTO.BMP", GIII_FS_READ, &h) == GIII_OK);
    char buf[8];
    CHECK(giii_storage_read(&st, b, h, buf, sizeof(buf)) == GIII_ERR_STALE_HANDLE);
    CHECK(giii_storage_read(&st, a, h, buf, sizeof(buf)) == 3);
    CHECK(memcmp(buf, "BMP", 3) == 0);
    CHECK(giii_storage_write(&st, a, h, "x", 1) == GIII_ERR_DENIED);
    CHECK(giii_storage_grant_media(&st, a, "../data/dev.t.b/x", GIII_FS_READ, &h) ==
          GIII_ERR_INVALID_ARG);
    CHECK(giii_storage_grant_media(&st, a, "photo.bmp", GIII_FS_WRITE | GIII_FS_TRUNCATE, &h) ==
          GIII_ERR_INVALID_ARG);
    CHECK(giii_storage_mount(&st, &fs, NULL) == GIII_ERR_BUSY);
    giii_storage_t second;
    giii_storage_usage_t second_usage[4];
    CHECK(giii_storage_init_named(&second, &sup, second_usage, 0, "giii.storage.sd") == GIII_OK);
    CHECK(giii_storage_mount_readonly(&second, &fs) == GIII_OK);
    CHECK(giii_storage_read(&second, a, h, buf, sizeof(buf)) == GIII_ERR_STALE_HANDLE);
    CHECK(giii_storage_close(&second, a, h) == GIII_ERR_STALE_HANDLE);
    CHECK(giii_storage_close(&st, a, h) == GIII_OK);
    CHECK(giii_storage_grant_media(&second, a, "photo.bmp", GIII_FS_READ, &h) == GIII_OK);
    CHECK(giii_storage_read(&second, a, h, buf, sizeof(buf)) == 3);
    CHECK(giii_storage_close(&second, a, h) == GIII_OK);
    CHECK(giii_storage_grant_media(&second, a, "photo.bmp", GIII_FS_WRITE, &h) == GIII_ERR_DENIED);
    CHECK(giii_storage_open(&second, a, GIII_AREA_DATA, "f", GIII_FS_WRITE, &h) == GIII_ERR_DENIED);
    CHECK(giii_storage_remove(&second, a, GIII_AREA_DATA, "f") == GIII_ERR_DENIED);
    giii_saves_t saves;
    CHECK(giii_storage_saves(&second, a, &saves) == GIII_ERR_DENIED);
    CHECK(giii_storage_grant_media(&st, a, "photo.bmp", GIII_FS_READ, &h) == GIII_OK);
    giii_storage_unmount(&st);
    CHECK(giii_storage_read(&st, a, h, buf, sizeof(buf)) == GIII_ERR_UNAVAILABLE);
    CHECK(giii_storage_close(&st, a, h) == GIII_OK);
}

int main(void)
{
    RUN(test_media_grant_and_readonly);
    RUN(test_private_data_and_isolation);
    RUN(test_quota);
    RUN(test_card_removal);
    RUN(test_owner_exit_closes_files);
    RUN(test_saves_through_service);
    giii_memfs_free(&mem);
    TEST_EXIT();
}
