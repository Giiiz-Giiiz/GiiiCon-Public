#include "giii/storage/memfs.h"
#include "giii/storage/secret.h"
#include "giii_test.h"

static uint8_t key_byte = 7;
static uint8_t nonce_id;
static bool fail_key, fail_random;

static giii_err_t key(void *ctx, uint8_t out[32])
{
    (void)ctx;
    memset(out, key_byte, 32);
    return fail_key ? GIII_ERR_UNAVAILABLE : GIII_OK;
}
static giii_err_t random_bytes(void *ctx, void *out, size_t len)
{
    (void)ctx;
    memset(out, ++nonce_id, len);
    return fail_random ? GIII_ERR_UNAVAILABLE : GIII_OK;
}
static const giii_secret_provider_t provider = {.key = key, .random = random_bytes};

static void test_sealed_records(void)
{
    giii_memfs_t mem;
    giii_fs_t fs;
    giii_saves_t saves;
    giii_memfs_init(&mem, &fs, 1u << 20);
    CHECK(giii_saves_init(&saves, &fs, "/secrets/os", 3) == GIII_OK);
    CHECK(giii_secret_write(&saves, &provider, "wifi", "password", 8) == GIII_OK);
    char out[32];
    size_t len = 99;
    CHECK(giii_secret_read(&saves, &provider, "wifi", out, sizeof(out), &len) == GIII_OK);
    CHECK(len == 8 && memcmp(out, "password", 8) == 0);
    uint8_t record[GIII_SECRET_MAX + 44], newer[GIII_SECRET_MAX + 44];
    giii_save_info_t info;
    CHECK(giii_save_read(&saves, "wifi", record, sizeof(record), &info) == GIII_OK);
    CHECK(info.length == 52 && memcmp(record + 44, "password", 8) != 0);
    CHECK(giii_secret_write(&saves, &provider, "wifi", "password", 8) == GIII_OK);
    CHECK(giii_save_read(&saves, "wifi", newer, sizeof(newer), &info) == GIII_OK);
    CHECK(memcmp(record + 4, newer + 4, 24) != 0);
    key_byte++;
    memset(out, 'x', sizeof(out));
    CHECK(giii_secret_read(&saves, &provider, "wifi", out, sizeof(out), &len) == GIII_ERR_CORRUPT);
    CHECK(len == 0);
    for (size_t i = 0; i < sizeof(out); i++) {
        CHECK(out[i] == 0);
    }
    key_byte--;
    /* Attacker recomputes the outer CRC: AEAD still rejects modified payload. */
    newer[44] ^= 1;
    CHECK(giii_save_write(&saves, "wifi", 1, newer, info.length) == GIII_OK);
    CHECK(giii_secret_read(&saves, &provider, "wifi", out, sizeof(out), &len) == GIII_ERR_CORRUPT);
    CHECK(giii_save_write(&saves, "other", 1, record, info.length) == GIII_OK);
    CHECK(giii_secret_read(&saves, &provider, "other", out, sizeof(out), &len) ==
          GIII_ERR_CORRUPT); /* bound to slot */
    giii_saves_t other;
    CHECK(giii_saves_init(&other, &fs, "/secrets/other", 3) == GIII_OK);
    CHECK(giii_save_write(&other, "wifi", 1, record, info.length) == GIII_OK);
    CHECK(giii_secret_read(&other, &provider, "wifi", out, sizeof(out), &len) ==
          GIII_ERR_CORRUPT); /* bound to store */
    CHECK(giii_saves_init(&other, &fs, "/data/dev.t.app", 3) == GIII_OK);
    CHECK(giii_secret_write(&other, &provider, "wifi", "password", 8) == GIII_ERR_DENIED);
    /* A trusted caller's malformed store must not bypass the backup boundary. */
    strcpy(other.dir, "/secrets/../data/dev.t.app");
    CHECK(giii_secret_write(&other, &provider, "wifi", "password", 8) == GIII_ERR_DENIED);
    fail_key = true;
    CHECK(giii_secret_write(&saves, &provider, "missing", "pw", 2) == GIII_ERR_UNAVAILABLE);
    fail_key = false;
    fail_random = true;
    CHECK(giii_secret_write(&saves, &provider, "missing", "pw", 2) == GIII_ERR_UNAVAILABLE);
    fail_random = false;
    CHECK(giii_save_read(&saves, "missing", record, sizeof(record), &info) == GIII_ERR_NOT_FOUND);
    CHECK(giii_secret_write(&saves, &provider, "empty", NULL, 0) == GIII_OK);
    CHECK(giii_secret_read(&saves, &provider, "empty", out, sizeof(out), &len) == GIII_OK);
    CHECK(len == 0);
    CHECK(giii_secret_write(&saves, &provider, "large", out, GIII_SECRET_MAX + 1) ==
          GIII_ERR_INVALID_ARG);
    CHECK(giii_secret_read(&saves, &provider, "other", out, 1, &len) == GIII_ERR_OVERFLOW);
    giii_memfs_free(&mem);
}

int main(void)
{
    RUN(test_sealed_records);
    TEST_EXIT();
}
