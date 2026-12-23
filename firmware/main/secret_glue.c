#include "secret_glue.h"

#include <string.h>

#include "bootloader_random.h"
#include "esp_random.h"
#include "giii/storage/secret.h"
#include "nvs.h"
#include "nvs_flash.h"

static giii_saves_t s_secrets;
static nvs_handle_t s_nvs;
static bool s_ready;
static bool s_store_ready;

static void wipe(void *buf, size_t len)
{
    volatile uint8_t *p = buf;
    while (len-- != 0)
        *p++ = 0;
}

static giii_err_t key(void *ctx, uint8_t out[32])
{
    (void)ctx;
    uint8_t material[48];
    size_t n = sizeof(material);
    esp_err_t e = nvs_get_blob(s_nvs, "material", material, &n);
    if (e == ESP_OK && n == sizeof(material))
        memcpy(out, material, 32);
    wipe(material, sizeof(material));
    return e == ESP_OK && n == 48 ? GIII_OK : GIII_ERR_CORRUPT;
}

/* Unique nonce, not fresh entropy. Commit the reservation BEFORE writing ciphertext.
 * Even a failed save consumes its nonce. NVS supplies atomic committed values. */
static giii_err_t nonce(void *ctx, void *out, size_t len)
{
    (void)ctx;
    uint8_t material[48];
    size_t n = sizeof(material);
    uint64_t counter = 0;
    esp_err_t e = nvs_get_blob(s_nvs, "material", material, &n);
    if (len != 24 || e != ESP_OK || n != sizeof(material) ||
        nvs_get_u64(s_nvs, "counter", &counter) != ESP_OK || counter == UINT64_MAX) {
        wipe(material, sizeof(material));
        return GIII_ERR_CORRUPT;
    }
    e = nvs_set_u64(s_nvs, "counter", counter + 1);
    if (e == ESP_OK)
        e = nvs_commit(s_nvs);
    if (e == ESP_OK) {
        memcpy(out, material + 32, 16);
        for (unsigned i = 0; i < 8; i++)
            ((uint8_t *)out)[16 + i] = (uint8_t)(counter >> (8 * i));
    }
    wipe(material, sizeof(material));
    return e == ESP_OK ? GIII_OK : GIII_ERR_IO;
}
static const giii_secret_provider_t s_provider = {.key = key, .random = nonce};

static int existing_record(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    (void)name;
    (void)is_dir;
    (void)size;
    *(bool *)ctx = true;
    return 1;
}

giii_err_t secret_glue_start(const giii_fs_t *fs)
{
    if (s_ready || fs == NULL)
        return GIII_ERR_STATE;
    giii_err_t err = giii_saves_init(&s_secrets, fs, "/secrets/os", 3);
    if (err != GIII_OK)
        return err;
    s_store_ready = true;
    /* Do not erase NVS on error: it contains other OS state and key custody. */
    if (nvs_flash_init() != ESP_OK || nvs_open("giii_secret", NVS_READWRITE, &s_nvs) != ESP_OK)
        return GIII_ERR_UNAVAILABLE;
    uint8_t material[48];
    size_t n = sizeof(material);
    esp_err_t e = nvs_get_blob(s_nvs, "material", material, &n);
    if (e == ESP_ERR_NVS_NOT_FOUND) {
        bool nonempty = false;
        giii_err_t listed = fs->list(fs->ctx, "/secrets/os", existing_record, &nonempty);
        if (listed != GIII_OK || nonempty) {
            e = ESP_FAIL; /* Never replace a lost key over existing ciphertext. */
        } else {
            bootloader_random_enable();
            esp_fill_random(material, sizeof(material));
            bootloader_random_disable();
            e = nvs_set_blob(s_nvs, "material", material, sizeof(material));
            if (e == ESP_OK)
                e = nvs_set_u64(s_nvs, "counter", 0);
            if (e == ESP_OK)
                e = nvs_commit(s_nvs);
        }
    } else if (e == ESP_OK && n != sizeof(material)) {
        e = ESP_FAIL;
    }
    wipe(material, sizeof(material));
    uint64_t counter;
    if (e != ESP_OK || nvs_get_u64(s_nvs, "counter", &counter) != ESP_OK) {
        nvs_close(s_nvs);
        return GIII_ERR_CORRUPT;
    }
    s_ready = true;
    return GIII_OK;
}

giii_err_t secret_glue_wifi_save(giii_wifi_t *wifi)
{
    if (!s_ready || wifi == NULL)
        return GIII_ERR_UNAVAILABLE;
    uint8_t buf[1024];
    size_t n = giii_wifi_save(wifi, buf, sizeof(buf));
    giii_err_t err =
        n != 0 ? giii_secret_write(&s_secrets, &s_provider, "wifi", buf, n) : GIII_ERR_NO_SPACE;
    wipe(buf, sizeof(buf));
    return err;
}

giii_err_t secret_glue_wifi_load(giii_wifi_t *wifi)
{
    if (!s_ready || wifi == NULL)
        return GIII_ERR_UNAVAILABLE;
    uint8_t buf[1024];
    size_t n;
    giii_err_t err = giii_secret_read(&s_secrets, &s_provider, "wifi", buf, sizeof(buf), &n);
    if (err == GIII_OK)
        err = giii_wifi_load(wifi, buf, n);
    wipe(buf, sizeof(buf));
    return err;
}

giii_err_t secret_glue_clear(void)
{
    if (!s_store_ready)
        return GIII_OK;
    /* Explicit owner reset can discard ciphertext even when its key is corrupt. */
    giii_err_t err = giii_fs_rmtree(s_secrets.fs, "/secrets/os");
    if (err != GIII_OK && err != GIII_ERR_NOT_FOUND)
        return err;
    if (!s_ready) {
        nvs_handle_t handle;
        if (nvs_flash_init() == ESP_OK &&
            nvs_open("giii_secret", NVS_READWRITE, &handle) == ESP_OK) {
            esp_err_t e = nvs_erase_all(handle); /* This namespace only, not OTA keys/state. */
            if (e == ESP_OK)
                e = nvs_commit(handle);
            nvs_close(handle);
            if (e != ESP_OK)
                return GIII_ERR_IO;
        }
        /* A new key is provisioned at next boot before RF/ADC initialization. */
    }
    return GIII_OK;
}
