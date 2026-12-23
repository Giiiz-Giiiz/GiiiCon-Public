#include "ota_glue.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "giii/buildinfo.h"
#include "giii/ota/dev_key.h"
#include "giii/ota/ota.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "giii.ota";

#define NVS_NS "giii.ota"
#define HEALTH_AFTER_US (10 * 1000 * 1000) /* healthy: running this long after the shell */
#define CLEAR_FAILS_US (60 * 1000 * 1000)  /* a crash after this is not a failed start */

typedef struct {
    uint8_t count;
    giii_ota_key_t keys[GIII_OTA_MAX_KEYS];
} owner_keys_t;

static giii_ota_t *s_ota; /* heap */
static giii_ota_keyring_t *s_ring;
static owner_keys_t *s_owner;
static esp_ota_handle_t s_handle;
static bool s_open;
static uint8_t s_fails;
static uint8_t s_prev_phase;
static bool s_safe;
static const char *s_safe_why = "";
static char s_notice[160];
static bool s_storage_ok;
static int64_t s_decided_us = -1;
static bool s_healthy, s_fails_cleared;
static int64_t s_restart_at;

/* --- NVS -------------------------------------------------------------------------------- */

static giii_err_t nvs_get(const char *key, void *buf, size_t len)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return GIII_ERR_NOT_FOUND;
    }
    size_t n = len;
    esp_err_t e = nvs_get_blob(h, key, buf, &n);
    nvs_close(h);
    return e == ESP_OK && n == len ? GIII_OK : GIII_ERR_NOT_FOUND;
}

static giii_err_t nvs_put(const char *key, const void *buf, size_t len)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return GIII_ERR_IO;
    }
    esp_err_t e = nvs_set_blob(h, key, buf, len);
    if (e == ESP_OK) {
        e = nvs_commit(h); /* atomic: the old or the new value survives a power cut */
    }
    nvs_close(h);
    return e == ESP_OK ? GIII_OK : GIII_ERR_IO;
}

/* --- the esp_ota backend ------------------------------------------------------------------ */

static const esp_partition_t *slot_part(int slot)
{
    return esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, (esp_partition_subtype_t)(ESP_PARTITION_SUBTYPE_APP_OTA_0 + slot),
        NULL);
}

static int slot_of(const esp_partition_t *p)
{
    return p != NULL && p->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1 ? 1 : 0;
}

static int f_running(void *c)
{
    (void)c;
    return slot_of(esp_ota_get_running_partition());
}

static int f_boot(void *c)
{
    (void)c;
    return slot_of(esp_ota_get_boot_partition());
}

static uint8_t f_state(void *c, int slot)
{
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(slot_part(slot), &st) != ESP_OK) {
        /* never selected through otadata: the factory-flashed slot is bootable */
        return slot == f_running(c) ? GIII_OTA_SLOT_VALID : GIII_OTA_SLOT_EMPTY;
    }
    switch (st) {
    case ESP_OTA_IMG_NEW:
        return GIII_OTA_SLOT_NEW;
    case ESP_OTA_IMG_PENDING_VERIFY:
        return GIII_OTA_SLOT_PENDING;
    case ESP_OTA_IMG_INVALID:
    case ESP_OTA_IMG_ABORTED:
        return GIII_OTA_SLOT_INVALID;
    default: /* VALID, UNDEFINED (flashed without rollback information) */
        return GIII_OTA_SLOT_VALID;
    }
}

static uint32_t f_size(void *c, int slot)
{
    (void)c;
    const esp_partition_t *p = slot_part(slot);
    return p != NULL ? (uint32_t)p->size : 0;
}

static void close_handle(void)
{
    if (s_open) {
        (void)esp_ota_abort(s_handle);
        s_open = false;
    }
}

static giii_err_t f_begin(void *c, int slot, uint32_t len)
{
    (void)c;
    close_handle();
    if (esp_ota_begin(slot_part(slot), len, &s_handle) != ESP_OK) { /* erases what len needs */
        return GIII_ERR_IO;
    }
    s_open = true;
    return GIII_OK;
}

static giii_err_t f_write(void *c, int slot, uint32_t off, const void *data, size_t len)
{
    (void)c;
    (void)slot;
    if (!s_open || esp_ota_write_with_offset(s_handle, data, len, off) != ESP_OK) {
        return GIII_ERR_IO;
    }
    return GIII_OK;
}

static giii_err_t f_read(void *c, int slot, uint32_t off, void *data, size_t len)
{
    (void)c;
    return esp_partition_read(slot_part(slot), off, data, len) == ESP_OK ? GIII_OK : GIII_ERR_IO;
}

static giii_err_t f_set_boot(void *c, int slot)
{
    (void)c;
    if (!s_open) {
        return GIII_ERR_STATE;
    }
    s_open = false;
    /* esp_ota_end checks that the slot holds a bootable app image */
    if (esp_ota_end(s_handle) != ESP_OK) {
        return GIII_ERR_CORRUPT;
    }
    return esp_ota_set_boot_partition(slot_part(slot)) == ESP_OK ? GIII_OK : GIII_ERR_IO;
}

static giii_err_t f_mark_valid(void *c)
{
    (void)c;
    return esp_ota_mark_app_valid_cancel_rollback() == ESP_OK ? GIII_OK : GIII_ERR_IO;
}

static giii_err_t f_load(void *c, void *rec, size_t len)
{
    (void)c;
    return nvs_get("rec", rec, len);
}

static giii_err_t f_save(void *c, const void *rec, size_t len)
{
    (void)c;
    return nvs_put("rec", rec, len);
}

static const giii_ota_flash_t s_flash = {f_running,    f_boot,  f_state, f_size,
                                         f_begin,      f_write, f_read,  f_set_boot,
                                         f_mark_valid, f_load,  f_save,  NULL};

/* --- keys --------------------------------------------------------------------------------- */

static bool parse_hex32(const char *s, uint8_t out[32])
{
    if (strlen(s) != 64) {
        return false;
    }
    for (int i = 0; i < 32; i++) {
        unsigned v = 0;
        if (sscanf(s + 2 * i, "%2x", &v) != 1) {
            return false;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

static void build_keyring(void)
{
    memset(s_ring, 0, sizeof(*s_ring));
    uint8_t pub[32];
    if (parse_hex32(CONFIG_GIII_OTA_OFFICIAL_KEY, pub)) {
        (void)giii_ota_keyring_add(s_ring, pub, GIII_OTA_KEY_OFFICIAL);
    }
#if CONFIG_GIII_OTA_TRUST_DEV_KEY
    static const uint8_t dev[32] = GIII_OTA_DEV_KEY;
    (void)giii_ota_keyring_add(s_ring, dev, GIII_OTA_KEY_DEV);
#endif
    if (nvs_get("keys", s_owner, sizeof(*s_owner)) != GIII_OK ||
        s_owner->count > GIII_OTA_MAX_KEYS) {
        memset(s_owner, 0, sizeof(*s_owner));
    }
    for (uint8_t i = 0; i < s_owner->count; i++) {
        const giii_ota_key_t *k = &s_owner->keys[i];
        giii_err_t e = giii_ota_keyring_add(s_ring, k->pub, GIII_OTA_KEY_OWNER);
        if (k->revoked && (e == GIII_OK || e == GIII_ERR_EXISTS)) {
            (void)giii_ota_keyring_revoke(s_ring, k->id); /* also revokes a built-in key */
        }
    }
}

/* --- boot ------------------------------------------------------------------------------- */

void ota_glue_early(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* NVS also holds credential keys and monotonic nonce reservations.
         * Erasing it automatically would lose keys and permit nonce reuse. */
        ESP_LOGW(TAG, "NVS unreadable (%s): preserving it for explicit recovery",
                 esp_err_to_name(e));
    }
    s_ota = heap_caps_calloc(1, sizeof(*s_ota), MALLOC_CAP_INTERNAL);
    s_ring = heap_caps_calloc(1, sizeof(*s_ring), MALLOC_CAP_INTERNAL);
    s_owner = heap_caps_calloc(1, sizeof(*s_owner), MALLOC_CAP_INTERNAL);
    if (e != ESP_OK || s_ota == NULL || s_ring == NULL || s_owner == NULL) {
        ESP_LOGE(TAG, "update state unavailable (%s)", esp_err_to_name(e));
        heap_caps_free(s_ota);
        heap_caps_free(s_ring);
        heap_caps_free(s_owner);
        s_ota = NULL;
        s_ring = NULL;
        s_owner = NULL;
        return;
    }
    /* failed starts in a row: a reset by a crash or a watchdog before the OS settled */
    esp_reset_reason_t why = esp_reset_reason();
    bool crash = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT ||
                 why == ESP_RST_WDT;
    if (nvs_get("fails", &s_fails, 1) != GIII_OK) {
        s_fails = 0;
    }
    s_fails = crash ? (uint8_t)(s_fails < 250 ? s_fails + 1 : s_fails) : 0;
    (void)nvs_put("fails", &s_fails, 1);

    giii_ota_record_t prev;
    s_prev_phase = nvs_get("rec", &prev, sizeof(prev)) == GIII_OK ? prev.phase : GIII_OTA_IDLE;
    build_keyring();
    const giii_build_info_t *bi = giii_build_info();
    giii_ota_policy_t p = {.board = bi->board,
                           .version = bi->os_version,
                           .security_floor = bi->security_version,
                           .settings_schema = bi->settings_schema,
                           .keys = s_ring};
    (void)giii_ota_init(s_ota, &s_flash, &p);
    const giii_ota_record_t *r = &s_ota->rec;
    if (r->phase == GIII_OTA_ROLLED_BACK && s_prev_phase != GIII_OTA_ROLLED_BACK) {
        (void)snprintf(s_notice, sizeof(s_notice),
                       "OS %.24s は起動を確認できなかったため、%.24s に戻しました", r->version,
                       r->from_version);
    } else if (r->phase == GIII_OTA_IDLE &&
               (s_prev_phase == GIII_OTA_RECEIVING || s_prev_phase == GIII_OTA_VERIFIED)) {
        (void)snprintf(s_notice, sizeof(s_notice),
                       "OS の更新が途中で止まりました。OS は変わっていません");
    }
    ESP_LOGI(TAG, "OS %s (security %u, floor %u) on slot %d: update %s%s%s, %u failed start(s)",
             bi->os_version, (unsigned)bi->security_version, (unsigned)r->security_floor,
             f_running(NULL), giii_ota_phase_name(r->phase), r->why[0] ? ": " : "", r->why,
             s_fails);
}

void ota_glue_decide(const ota_glue_decide_t *in)
{
    s_storage_ok = in->storage_ok;
    s_decided_us = esp_timer_get_time();
    if (s_ota == NULL) {
        return;
    }
    bool key = false;
    if (in->safe_key != NULL) {
        /* the owner presses the power key while the boot screen is up */
        for (int i = 0; i < 6 && !key; i++) {
            key = in->safe_key();
            if (!key) {
                vTaskDelay(pdMS_TO_TICKS(50));
            }
        }
    }
    giii_boot_inputs_t bi = {.failed_boots = s_fails,
                             .safe_requested = key || in->recovery_requested,
                             .settings_corrupt = in->settings_corrupt,
                             .update_trial = s_ota->rec.phase == GIII_OTA_TRIAL};
    giii_boot_decision_t d = giii_boot_decide(&bi);
    if (d.rollback) {
        ESP_LOGE(TAG, "%s: back to the previous OS", d.why);
        (void)snprintf(s_ota->rec.why, sizeof(s_ota->rec.why), "%s", d.why);
        (void)nvs_put("rec", &s_ota->rec, sizeof(s_ota->rec));
        (void)esp_ota_mark_app_invalid_rollback_and_reboot();
    }
    s_safe = d.safe_mode;
    /* for the shell's notice (Japanese UI) */
    s_safe_why = key                      ? "電源ボタンで要求されました"
                 : in->recovery_requested ? "復旧モードで再起動しました"
                 : bi.failed_boots >= GIII_BOOT_SAFE_AFTER ? "起動に続けて失敗しました"
                                                           : "OS の設定を読めませんでした";
    if (s_safe) {
        ESP_LOGW(TAG, "SAFE MODE: %s", d.why);
    }
}

bool ota_glue_safe_mode(void)
{
    return s_safe;
}

const char *ota_glue_safe_why(void)
{
    return s_safe_why;
}

const char *ota_glue_notice(void)
{
    return s_notice;
}

void ota_glue_poll(int64_t now_us)
{
    if (s_restart_at != 0 && now_us >= s_restart_at) {
        ESP_LOGW(TAG, "restarting into the new OS");
        esp_restart();
    }
    if (s_ota == NULL || s_decided_us < 0) {
        return;
    }
    if (!s_healthy && s_storage_ok && now_us - s_decided_us >= HEALTH_AFTER_US) {
        /* healthy: the supervisor, storage and shell have run for a while */
        s_healthy = true;
        if (s_ota->rec.phase == GIII_OTA_TRIAL) {
            giii_err_t e = giii_ota_commit(s_ota);
            ESP_LOGI(TAG, "trial of OS %s: %s", s_ota->rec.version,
                     e == GIII_OK ? "healthy, committed" : giii_err_name(e));
            if (e == GIII_OK) {
                (void)snprintf(s_notice, sizeof(s_notice), "OS を %.24s に更新しました",
                               s_ota->rec.version);
            }
        }
    }
    if (!s_fails_cleared && now_us - s_decided_us >= CLEAR_FAILS_US) {
        s_fails_cleared = true;
        s_fails = 0;
        (void)nvs_put("fails", &s_fails, 1);
    }
}

uint8_t ota_glue_progress(void)
{
    if (s_ota == NULL || s_ota->rec.phase != GIII_OTA_RECEIVING || s_ota->hdr.image_len == 0)
        return 0;
    uint64_t pct = (uint64_t)s_ota->written * 100u / s_ota->hdr.image_len;
    return (uint8_t)((pct > 100 ? 100 : pct) + 1);
}

/* --- USB ------------------------------------------------------------------------------- */

static const char *kind_name(uint8_t k)
{
    return k == GIII_OTA_KEY_OFFICIAL ? "公式" : k == GIII_OTA_KEY_OWNER ? "所有者" : "開発用";
}

static giii_err_t u_check(void *ctx, const uint8_t *h, size_t n, char *detail, size_t cap)
{
    (void)ctx;
    giii_ota_header_t hdr;
    s_ota->policy.slot_size = f_size(NULL, f_running(NULL) == 0 ? 1 : 0);
    giii_err_t e = giii_ota_parse_header(h, n, &s_ota->policy, &hdr, detail, cap);
    if (e == GIII_OK) {
        (void)snprintf(detail, cap, "OS %.24s -> %.24s (security %u, %s key, %u KB)",
                       s_ota->policy.version, hdr.version, (unsigned)hdr.security_version,
                       kind_name(hdr.key_kind), (unsigned)(hdr.image_len / 1024));
    }
    return e;
}

static giii_err_t u_begin(void *ctx, char *why, size_t n)
{
    (void)ctx;
    giii_err_t e = giii_ota_begin(s_ota);
    if (e != GIII_OK) {
        (void)snprintf(why, n, "an OS trial is running: it must commit or roll back first");
    }
    return e;
}

static giii_err_t u_write(void *ctx, const uint8_t *d, size_t len, char *why, size_t n)
{
    (void)ctx;
    return giii_ota_feed(s_ota, d, len, why, n);
}

static giii_err_t u_finish(void *ctx, char *why, size_t n)
{
    (void)ctx;
    giii_err_t e = giii_ota_finish(s_ota, why, n);
    close_handle();
    if (e == GIII_OK) {
        s_restart_at = esp_timer_get_time() + 1500 * 1000; /* the answer goes out first */
    }
    return e;
}

static void u_abort(void *ctx)
{
    (void)ctx;
    giii_ota_abort(s_ota);
    close_handle();
}

static giii_err_t u_key(void *ctx, const uint8_t pub[32], bool revoke, char *why, size_t n)
{
    (void)ctx;
    uint8_t id[8];
    giii_ota_key_id(pub, id);
    giii_err_t e = revoke ? giii_ota_keyring_revoke(s_ring, id)
                          : giii_ota_keyring_add(s_ring, pub, GIII_OTA_KEY_OWNER);
    if (e != GIII_OK) {
        (void)snprintf(why, n, "%s",
                       e == GIII_ERR_DENIED      ? "that key was revoked on this device"
                       : e == GIII_ERR_EXISTS    ? "already trusted"
                       : e == GIII_ERR_NOT_FOUND ? "no such key"
                                                 : "no room for another key");
        return e;
    }
    /* remember the owner's decision: an added key, or a revocation (also of a built-in) */
    int i = 0;
    while (i < s_owner->count && memcmp(s_owner->keys[i].id, id, 8) != 0) {
        i++;
    }
    if (i == s_owner->count) {
        if (s_owner->count >= GIII_OTA_MAX_KEYS) {
            (void)snprintf(why, n, "no room for another key");
            return GIII_ERR_NO_SPACE;
        }
        s_owner->count++;
    }
    memcpy(s_owner->keys[i].pub, pub, 32);
    memcpy(s_owner->keys[i].id, id, 8);
    s_owner->keys[i].kind = GIII_OTA_KEY_OWNER;
    s_owner->keys[i].revoked = revoke;
    return nvs_put("keys", s_owner, sizeof(*s_owner));
}

void ota_glue_usb(giii_usb_server_config_t *cfg)
{
    if (s_ota == NULL) {
        return;
    }
    cfg->os_check = u_check;
    cfg->os_begin = u_begin;
    cfg->os_write = u_write;
    cfg->os_finish = u_finish;
    cfg->os_abort = u_abort;
    cfg->os_key = u_key;
}

void ota_glue_devinfo(giii_usb_devinfo_t *d)
{
    const giii_build_info_t *bi = giii_build_info();
    (void)snprintf(d->os_version, sizeof(d->os_version), "%s", bi->os_version);
    d->safe_mode = s_safe;
    if (s_ota != NULL) {
        d->security_version = s_ota->rec.security_floor;
        (void)snprintf(d->update, sizeof(d->update), "%s %.24s%s%.80s",
                       giii_ota_phase_name(s_ota->rec.phase), s_ota->rec.version,
                       s_ota->rec.why[0] ? ": " : "", s_ota->rec.why);
    }
}

/* --- boot suite --------------------------------------------------------------------------- */

extern const uint8_t good_gos_start[] asm("_binary_good_gos_start");
extern const uint8_t good_gos_end[] asm("_binary_good_gos_end");
extern const uint8_t other_board_gos_start[] asm("_binary_other_board_gos_start");

void ota_glue_selftest(giii_measure_t *m)
{
    if (s_ota == NULL) {
        giii_measure_result(m, "ota.boot_state", false, "update state unavailable");
        return;
    }
    char why[160];
    const esp_partition_t *run = esp_ota_get_running_partition();
    (void)snprintf(why, sizeof(why), "running %s (%s), update %s, %u failed start(s)",
                   run != NULL ? run->label : "?",
                   f_state(NULL, f_running(NULL)) == GIII_OTA_SLOT_VALID ? "valid" : "on trial",
                   giii_ota_phase_name(s_ota->rec.phase), s_fails);
    giii_measure_result(m, "ota.boot_state", run != NULL, why);

#if CONFIG_GIII_OTA_TRUST_DEV_KEY
    /* the fixtures are made by the PC tool (tests/fixtures/ota) */
    giii_ota_header_t hdr;
    giii_ota_policy_t p = s_ota->policy;
    p.slot_size = f_size(NULL, 1 - f_running(NULL));
    giii_err_t e = giii_ota_parse_header(other_board_gos_start, GIII_OTA_HEADER_LEN, &p, &hdr, why,
                                         sizeof(why));
    giii_measure_result(m, "ota.refuse_other_board", e == GIII_ERR_INCOMPATIBLE, why);

    /* write the inactive slot through esp_ota, read it back and check its hash; the payload
     * is not an app image, so making it the boot slot must fail and nothing changes */
    const esp_partition_t *boot_before = esp_ota_get_boot_partition();
    int64_t t0 = esp_timer_get_time();
    e = giii_ota_begin(s_ota);
    size_t len = (size_t)(good_gos_end - good_gos_start);
    for (size_t off = 0; e == GIII_OK && off < len; off += 100) {
        e = giii_ota_feed(s_ota, good_gos_start + off, len - off < 100 ? len - off : 100, why,
                          sizeof(why));
    }
    why[0] = '\0';
    giii_err_t fe = e == GIII_OK ? giii_ota_finish(s_ota, why, sizeof(why)) : e;
    close_handle();
    bool ok = e == GIII_OK && fe != GIII_OK && strstr(why, "select the new slot") != NULL &&
              esp_ota_get_boot_partition() == boot_before;
    char detail[300];
    (void)snprintf(detail, sizeof(detail),
                   "%u bytes written to the inactive slot and read back in %lld ms; a non-app "
                   "image was not made bootable (%s)",
                   (unsigned)(len - GIII_OTA_HEADER_LEN),
                   (long long)((esp_timer_get_time() - t0) / 1000), why);
    giii_measure_result(m, "ota.write_verify_inactive", ok, detail);
#endif
}
