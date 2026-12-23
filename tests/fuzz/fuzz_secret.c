#include "giii/storage/memfs.h"
#include "giii/storage/secret.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static giii_err_t test_key(void *ctx, uint8_t out[32])
{
    (void)ctx;
    memset(out, 0x5a, 32); /* Public fixture key, never a firmware key. */
    return GIII_OK;
}
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > GIII_SECRET_MAX + 44)
        return 0;
    giii_memfs_t mem;
    giii_fs_t fs;
    giii_saves_t saves;
    giii_memfs_init(&mem, &fs, 32768);
    if (giii_saves_init(&saves, &fs, "/secrets/fuzz", 2) == GIII_OK &&
        giii_save_write(&saves, "record", 1, data, (uint32_t)size) == GIII_OK) {
        uint8_t out[GIII_SECRET_MAX];
        memset(out, 0xa5, sizeof(out));
        size_t len;
        const giii_secret_provider_t p = {.key = test_key};
        giii_err_t err = giii_secret_read(&saves, &p, "record", out, sizeof(out), &len);
        if (err != GIII_OK) {
            if (len != 0)
                abort();
            for (size_t i = 0; i < sizeof(out); i++)
                if (out[i] != 0)
                    abort();
        }
    }
    giii_memfs_free(&mem);
    return 0;
}
