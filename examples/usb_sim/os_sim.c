#include "os_sim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/ota/dev_key.h"
#include "giii/ota/ota.h"

#define SLOT_SIZE (2u << 20)

static struct {
    uint8_t *data[2];
    uint8_t st[2];
    int running, boot;
    giii_ota_record_t rec;
    bool have_rec;
    char version[2][25];
    uint32_t security[2];
} f;

static giii_ota_t ota;
static giii_ota_keyring_t ring;

static int f_running(void *c)
{
    (void)c;
    return f.running;
}
static int f_boot(void *c)
{
    (void)c;
    return f.boot;
}
static uint8_t f_state(void *c, int s)
{
    (void)c;
    return f.st[s];
}
static uint32_t f_size(void *c, int s)
{
    (void)c;
    (void)s;
    return SLOT_SIZE;
}
static giii_err_t f_begin(void *c, int s, uint32_t len)
{
    (void)c;
    if (s == f.running || len > SLOT_SIZE) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(f.data[s], 0xff, SLOT_SIZE);
    f.st[s] = GIII_OTA_SLOT_EMPTY;
    return GIII_OK;
}
static giii_err_t f_write(void *c, int s, uint32_t off, const void *d, size_t len)
{
    (void)c;
    if (s == f.running || off + len > SLOT_SIZE) {
        return GIII_ERR_INVALID_ARG;
    }
    memcpy(f.data[s] + off, d, len);
    return GIII_OK;
}
static giii_err_t f_read(void *c, int s, uint32_t off, void *d, size_t len)
{
    (void)c;
    if (off + len > SLOT_SIZE) {
        return GIII_ERR_INVALID_ARG;
    }
    memcpy(d, f.data[s] + off, len);
    return GIII_OK;
}
static giii_err_t f_set_boot(void *c, int s)
{
    (void)c;
    f.st[s] = GIII_OTA_SLOT_NEW;
    f.boot = s;
    return GIII_OK;
}
static giii_err_t f_mark_valid(void *c)
{
    (void)c;
    f.st[f.running] = GIII_OTA_SLOT_VALID;
    return GIII_OK;
}
static giii_err_t f_load(void *c, void *rec, size_t len)
{
    (void)c;
    if (!f.have_rec || len != sizeof(f.rec)) {
        return GIII_ERR_NOT_FOUND;
    }
    memcpy(rec, &f.rec, len);
    return GIII_OK;
}
static giii_err_t f_save(void *c, const void *rec, size_t len)
{
    (void)c;
    if (len != sizeof(f.rec)) {
        return GIII_ERR_INVALID_ARG;
    }
    memcpy(&f.rec, rec, len);
    f.have_rec = true;
    return GIII_OK;
}

static const giii_ota_flash_t flash = {f_running,    f_boot,  f_state, f_size,
                                       f_begin,      f_write, f_read,  f_set_boot,
                                       f_mark_valid, f_load,  f_save,  NULL};

static void start(void)
{
    giii_ota_policy_t p = {.board = "m5stack-cores3-lite",
                           .version = f.version[f.running],
                           .security_floor = f.security[f.running],
                           .settings_schema = 1,
                           .slot_size = SLOT_SIZE,
                           .keys = &ring};
    (void)giii_ota_init(&ota, &flash, &p);
}

static giii_err_t check(void *ctx, const uint8_t *h, size_t n, char *detail, size_t cap)
{
    (void)ctx;
    giii_ota_header_t hdr;
    giii_err_t e = giii_ota_parse_header(h, n, &ota.policy, &hdr, detail, cap);
    if (e == GIII_OK) {
        (void)snprintf(detail, cap, "%s -> %s (security %u)", ota.policy.version, hdr.version,
                       (unsigned)hdr.security_version);
    }
    return e;
}
static giii_err_t begin(void *ctx, char *why, size_t n)
{
    (void)ctx;
    giii_err_t e = giii_ota_begin(&ota);
    if (e != GIII_OK) {
        (void)snprintf(why, n, "an update is already in progress");
    }
    return e;
}
static giii_err_t feed(void *ctx, const uint8_t *d, size_t len, char *why, size_t n)
{
    (void)ctx;
    return giii_ota_feed(&ota, d, len, why, n);
}
static giii_err_t finish(void *ctx, char *why, size_t n)
{
    (void)ctx;
    giii_err_t e = giii_ota_finish(&ota, why, n);
    if (e != GIII_OK) {
        return e;
    }
    /* the device restarts: the bootloader tries the new slot, the health check commits */
    int s = f.boot;
    (void)snprintf(f.version[s], sizeof(f.version[s]), "%s", ota.hdr.version);
    f.security[s] = ota.hdr.security_version;
    f.st[s] = GIII_OTA_SLOT_PENDING;
    f.running = s;
    start();
    e = giii_ota_commit(&ota);
    (void)fprintf(stderr, "[device] restarted into OS %s: %s\n", f.version[s],
                  e == GIII_OK ? "healthy, committed" : "commit failed");
    return GIII_OK;
}
static void abort_update(void *ctx)
{
    (void)ctx;
    giii_ota_abort(&ota);
}
static giii_err_t key(void *ctx, const uint8_t pub[32], bool revoke, char *why, size_t n)
{
    (void)ctx;
    uint8_t id[8];
    giii_ota_key_id(pub, id);
    giii_err_t e = revoke ? giii_ota_keyring_revoke(&ring, id)
                          : giii_ota_keyring_add(&ring, pub, GIII_OTA_KEY_OWNER);
    if (e != GIII_OK) {
        (void)snprintf(why, n, "%s", giii_err_name(e));
    }
    return e;
}

void os_sim_init(giii_usb_server_config_t *cfg)
{
    static const uint8_t dev[32] = GIII_OTA_DEV_KEY;
    f.data[0] = malloc(SLOT_SIZE);
    f.data[1] = malloc(SLOT_SIZE);
    if (f.data[0] == NULL || f.data[1] == NULL) {
        return;
    }
    f.st[0] = GIII_OTA_SLOT_VALID;
    (void)snprintf(f.version[0], sizeof(f.version[0]), "0.1.0");
    f.security[0] = 1;
    (void)giii_ota_keyring_add(&ring, dev, GIII_OTA_KEY_DEV);
    start();
    cfg->os_check = check;
    cfg->os_begin = begin;
    cfg->os_write = feed;
    cfg->os_finish = finish;
    cfg->os_abort = abort_update;
    cfg->os_key = key;
}

void os_sim_devinfo(giii_usb_devinfo_t *d)
{
    (void)snprintf(d->os_version, sizeof(d->os_version), "%s", f.version[f.running]);
    d->security_version = ota.rec.security_floor;
    (void)snprintf(d->update, sizeof(d->update), "%s %.24s%s%.80s",
                   giii_ota_phase_name(ota.rec.phase), ota.rec.version, ota.rec.why[0] ? ": " : "",
                   ota.rec.why);
}
