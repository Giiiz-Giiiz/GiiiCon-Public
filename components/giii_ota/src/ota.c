#include "giii/ota/ota.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RECORD_MAGIC 0x4F544131u /* "OTA1" */

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* --- keys -------------------------------------------------------------------------------- */

void giii_ota_key_id(const uint8_t pub[32], uint8_t id[8])
{
    uint8_t h[GIII_SHA256_LEN];
    giii_sha256(pub, 32, h);
    memcpy(id, h, 8);
}

giii_err_t giii_ota_keyring_add(giii_ota_keyring_t *r, const uint8_t pub[32], uint8_t kind)
{
    uint8_t id[8];
    giii_ota_key_id(pub, id);
    for (uint8_t i = 0; i < r->count; i++) {
        if (memcmp(r->keys[i].id, id, 8) == 0) {
            return r->keys[i].revoked ? GIII_ERR_DENIED : GIII_ERR_EXISTS;
        }
    }
    if (r->count >= GIII_OTA_MAX_KEYS || kind > GIII_OTA_KEY_DEV) {
        return GIII_ERR_NO_SPACE;
    }
    giii_ota_key_t *k = &r->keys[r->count++];
    memcpy(k->pub, pub, 32);
    memcpy(k->id, id, 8);
    k->kind = kind;
    k->revoked = false;
    return GIII_OK;
}

giii_err_t giii_ota_keyring_revoke(giii_ota_keyring_t *r, const uint8_t id[8])
{
    for (uint8_t i = 0; i < r->count; i++) {
        if (memcmp(r->keys[i].id, id, 8) == 0) {
            r->keys[i].revoked = true; /* kept, so it cannot be added again */
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

/* --- versions ----------------------------------------------------------------------------- */

static void semver_parts(const char *s, unsigned long v[3])
{
    v[0] = v[1] = v[2] = 0;
    for (int i = 0; i < 3 && s != NULL && *s != '\0'; i++) {
        char *end = NULL;
        v[i] = strtoul(s, &end, 10);
        s = end != NULL && *end == '.' ? end + 1 : NULL;
    }
}

int giii_ota_semver_cmp(const char *a, const char *b)
{
    unsigned long x[3], y[3];
    semver_parts(a, x);
    semver_parts(b, y);
    for (int i = 0; i < 3; i++) {
        if (x[i] != y[i]) {
            return x[i] < y[i] ? -1 : 1;
        }
    }
    return 0;
}

static bool field_str(const uint8_t *p, size_t cap, char *out)
{
    if (memchr(p, '\0', cap) == NULL) {
        return false; /* must be terminated inside its field */
    }
    memcpy(out, p, cap);
    out[cap] = '\0';
    return true;
}

giii_err_t giii_ota_parse_header(const uint8_t *buf, size_t len, const giii_ota_policy_t *p,
                                 giii_ota_header_t *out, char *why, size_t why_len)
{
    memset(out, 0, sizeof(*out));
    if (len < GIII_OTA_HEADER_LEN || memcmp(buf, "GOS1", 4) != 0) {
        (void)snprintf(why, why_len, "not a GiiiCon OS image (GOS1)");
        return GIII_ERR_CORRUPT;
    }
    if (rd16(buf + 4) != GIII_OTA_HEADER_LEN || rd16(buf + 6) != 0) {
        (void)snprintf(why, why_len, "image metadata of an unknown format (header %u, flags %u)",
                       (unsigned)rd16(buf + 4), (unsigned)rd16(buf + 6));
        return GIII_ERR_INCOMPATIBLE;
    }
    if (!field_str(buf + 8, 32, out->board) || !field_str(buf + 40, 24, out->version) ||
        !field_str(buf + 108, 32, out->build_id)) {
        (void)snprintf(why, why_len, "image metadata is malformed");
        return GIII_ERR_CORRUPT;
    }
    out->security_version = rd32(buf + 64);
    out->settings_schema = rd32(buf + 68);
    out->image_len = rd32(buf + 72);
    memcpy(out->sha256, buf + 76, 32);
    memcpy(out->key_id, buf + 140, 8);
    const giii_ota_key_t *key = NULL;
    for (uint8_t i = 0; p->keys != NULL && i < p->keys->count; i++) {
        if (memcmp(p->keys->keys[i].id, out->key_id, 8) == 0) {
            key = &p->keys->keys[i];
        }
    }
    char kid[17];
    giii_hex(out->key_id, 8, kid);
    if (key == NULL) {
        (void)snprintf(why, why_len, "signed with a key this device does not know (%s)", kid);
        return GIII_ERR_DENIED;
    }
    if (key->revoked) {
        (void)snprintf(why, why_len, "signed with a revoked key (%s)", kid);
        return GIII_ERR_DENIED;
    }
    if (!giii_ed25519_verify(buf + 160, key->pub, buf, 160)) {
        (void)snprintf(why, why_len, "the signature does not match: the image was altered");
        return GIII_ERR_DENIED;
    }
    out->key_kind = key->kind;
    /* from here on the metadata is the signer's word */
    if (strcmp(out->board, p->board) != 0) {
        (void)snprintf(why, why_len, "for board %s; this device is %s", out->board, p->board);
        return GIII_ERR_INCOMPATIBLE;
    }
    if (out->security_version < p->security_floor) {
        (void)snprintf(why, why_len,
                       "security version %u is below %u, the newest this device ran: older "
                       "OS versions with known problems cannot be installed",
                       (unsigned)out->security_version, (unsigned)p->security_floor);
        return GIII_ERR_DENIED;
    }
    if (giii_ota_semver_cmp(out->version, p->version) < 0 && !p->allow_older) {
        (void)snprintf(why, why_len, "version %s is older than the running %s", out->version,
                       p->version);
        return GIII_ERR_DENIED;
    }
    if (out->image_len == 0 || out->image_len > p->slot_size) {
        (void)snprintf(why, why_len, "image of %u bytes does not fit the %u-byte slot",
                       (unsigned)out->image_len, (unsigned)p->slot_size);
        return GIII_ERR_NO_SPACE;
    }
    if (out->settings_schema == 0) {
        (void)snprintf(why, why_len, "image metadata without a settings schema");
        return GIII_ERR_INCOMPATIBLE;
    }
    return GIII_OK;
}

/* --- the update record --------------------------------------------------------------------- */

const char *giii_ota_phase_name(uint8_t phase)
{
    static const char *const names[] = {"idle",  "receiving", "verified",   "reboot",
                                        "trial", "committed", "rolled back"};
    return phase < sizeof(names) / sizeof(names[0]) ? names[phase] : "unknown";
}

static void save(giii_ota_t *o)
{
    o->rec.magic = RECORD_MAGIC;
    (void)o->flash->save_record(o->flash->ctx, &o->rec, sizeof(o->rec));
}

static void set_why(giii_ota_t *o, const char *why)
{
    (void)snprintf(o->rec.why, sizeof(o->rec.why), "%s", why);
}

giii_err_t giii_ota_init(giii_ota_t *o, const giii_ota_flash_t *flash,
                         const giii_ota_policy_t *policy)
{
    memset(o, 0, sizeof(*o));
    o->flash = flash;
    o->policy = *policy;
    bool have = flash->load_record(flash->ctx, &o->rec, sizeof(o->rec)) == GIII_OK &&
                o->rec.magic == RECORD_MAGIC;
    if (!have) {
        memset(&o->rec, 0, sizeof(o->rec));
        o->rec.phase = GIII_OTA_IDLE;
        o->rec.slot = o->rec.from = -1;
    }
    int running = flash->running(flash->ctx);
    uint8_t phase = o->rec.phase;
    if (phase >= GIII_OTA_RECEIVING && phase <= GIII_OTA_TRIAL) {
        uint8_t st = running == o->rec.slot ? flash->state(flash->ctx, running) : 0;
        if (st == GIII_OTA_SLOT_PENDING) {
            /* the new OS runs (also when the power went between switching the boot slot
             * and recording it): the health check commits it */
            o->rec.phase = GIII_OTA_TRIAL;
            o->rec.boots++;
        } else if (st == GIII_OTA_SLOT_VALID) {
            /* committed; the record write after it was lost */
            o->rec.phase = GIII_OTA_COMMITTED;
            if (o->rec.security_version > o->rec.security_floor) {
                o->rec.security_floor = o->rec.security_version;
            }
        } else if (phase == GIII_OTA_RECEIVING || phase == GIII_OTA_VERIFIED) {
            /* the power went while writing / checking: the boot slot never changed */
            o->rec.phase = GIII_OTA_IDLE;
            set_why(o, "an update was interrupted before it was complete; the OS did not change");
        } else {
            o->rec.phase = GIII_OTA_ROLLED_BACK;
            set_why(o, "the new OS did not pass its first start; the previous OS runs again");
        }
    }
    /* the floor never goes below what a committed OS is; a trial raises it at its commit */
    if (o->rec.phase != GIII_OTA_TRIAL && o->rec.security_floor < policy->security_floor) {
        o->rec.security_floor = policy->security_floor;
    }
    o->policy.security_floor = o->rec.security_floor;
    save(o);
    return GIII_OK;
}

giii_err_t giii_ota_begin(giii_ota_t *o)
{
    if (o->rec.phase == GIII_OTA_RECEIVING || o->rec.phase == GIII_OTA_REBOOT ||
        o->rec.phase == GIII_OTA_TRIAL) {
        return GIII_ERR_BUSY; /* one update at a time; a trial must commit or roll back */
    }
    o->head_len = 0;
    o->written = 0;
    memset(&o->hdr, 0, sizeof(o->hdr));
    return GIII_OK;
}

giii_err_t giii_ota_feed(giii_ota_t *o, const uint8_t *data, size_t len, char *why, size_t why_len)
{
    const giii_ota_flash_t *f = o->flash;
    while (len > 0 && o->head_len < GIII_OTA_HEADER_LEN) {
        o->head[o->head_len++] = *data++;
        len--;
        if (o->head_len < GIII_OTA_HEADER_LEN) {
            continue;
        }
        int target = f->running(f->ctx) == 0 ? 1 : 0;
        o->policy.slot_size = f->size(f->ctx, target);
        giii_err_t err =
            giii_ota_parse_header(o->head, o->head_len, &o->policy, &o->hdr, why, why_len);
        if (err != GIII_OK) {
            o->head_len = 0;
            return err; /* refused before a byte is written */
        }
        err = f->begin(f->ctx, target, o->hdr.image_len);
        if (err != GIII_OK) {
            (void)snprintf(why, why_len, "could not erase slot %d", target);
            o->head_len = 0;
            return err;
        }
        o->rec.phase = GIII_OTA_RECEIVING;
        o->rec.slot = (int8_t)target;
        o->rec.from = (int8_t)f->running(f->ctx);
        o->rec.boots = 0;
        (void)snprintf(o->rec.version, sizeof(o->rec.version), "%s", o->hdr.version);
        (void)snprintf(o->rec.from_version, sizeof(o->rec.from_version), "%s", o->policy.version);
        o->rec.security_version = o->hdr.security_version;
        o->rec.settings_schema = o->hdr.settings_schema;
        o->rec.why[0] = '\0';
        save(o);
        giii_sha256_init(&o->sha);
    }
    if (len == 0) {
        return GIII_OK;
    }
    if (o->rec.phase != GIII_OTA_RECEIVING) {
        return GIII_ERR_STATE;
    }
    if (len > o->hdr.image_len - o->written) {
        (void)snprintf(why, why_len, "more data than the image header announced");
        return GIII_ERR_CORRUPT;
    }
    giii_err_t err = f->write(f->ctx, o->rec.slot, o->written, data, len);
    if (err != GIII_OK) {
        (void)snprintf(why, why_len, "flash write failed at %u", (unsigned)o->written);
        return err;
    }
    giii_sha256_update(&o->sha, data, len);
    o->written += (uint32_t)len;
    return GIII_OK;
}

void giii_ota_abort(giii_ota_t *o)
{
    if (o->rec.phase == GIII_OTA_RECEIVING || o->rec.phase == GIII_OTA_VERIFIED) {
        o->rec.phase = GIII_OTA_IDLE;
        set_why(o, "the update was cancelled; the OS did not change");
        save(o);
    }
    o->head_len = 0;
}

giii_err_t giii_ota_finish(giii_ota_t *o, char *why, size_t why_len)
{
    const giii_ota_flash_t *f = o->flash;
    if (o->rec.phase != GIII_OTA_RECEIVING || o->written != o->hdr.image_len) {
        (void)snprintf(why, why_len, "the image is incomplete (%u of %u bytes)",
                       (unsigned)o->written, (unsigned)o->hdr.image_len);
        giii_ota_abort(o);
        return GIII_ERR_STATE;
    }
    uint8_t got[GIII_SHA256_LEN];
    giii_sha256_final(&o->sha, got);
    /* read back what the flash holds now, not what was sent */
    giii_sha256_t h;
    giii_sha256_init(&h);
    uint8_t buf[256];
    giii_err_t err = GIII_OK;
    for (uint32_t off = 0; err == GIII_OK && off < o->written;) {
        size_t n = o->written - off < sizeof(buf) ? o->written - off : sizeof(buf);
        err = f->read(f->ctx, o->rec.slot, off, buf, n);
        giii_sha256_update(&h, buf, n);
        off += (uint32_t)n;
    }
    uint8_t back[GIII_SHA256_LEN];
    giii_sha256_final(&h, back);
    if (err != GIII_OK || !giii_ct_equal(got, o->hdr.sha256, 32) ||
        !giii_ct_equal(back, o->hdr.sha256, 32)) {
        (void)snprintf(why, why_len,
                       err != GIII_OK ? "could not read the slot back"
                       : !giii_ct_equal(got, o->hdr.sha256, 32)
                           ? "the image does not match its signed hash"
                           : "the flash does not hold what was written");
        o->rec.phase = GIII_OTA_IDLE;
        set_why(o, why);
        save(o);
        return GIII_ERR_CORRUPT;
    }
    o->rec.phase = GIII_OTA_VERIFIED;
    save(o);
    err = f->set_boot(f->ctx, o->rec.slot);
    if (err != GIII_OK) {
        (void)snprintf(why, why_len, "could not select the new slot");
        o->rec.phase = GIII_OTA_IDLE;
        set_why(o, why);
        save(o);
        return err;
    }
    o->rec.phase = GIII_OTA_REBOOT;
    save(o);
    return GIII_OK; /* the caller restarts */
}

giii_err_t giii_ota_commit(giii_ota_t *o)
{
    const giii_ota_flash_t *f = o->flash;
    if (o->rec.phase != GIII_OTA_TRIAL || f->running(f->ctx) != o->rec.slot) {
        return GIII_ERR_STATE;
    }
    giii_err_t err = f->mark_valid(f->ctx);
    if (err != GIII_OK) {
        return err;
    }
    if (o->rec.security_version > o->rec.security_floor) {
        o->rec.security_floor = o->rec.security_version; /* no way back below it */
    }
    o->policy.security_floor = o->rec.security_floor;
    o->rec.phase = GIII_OTA_COMMITTED;
    o->rec.why[0] = '\0';
    save(o);
    return GIII_OK;
}

/* --- boot decisions ------------------------------------------------------------------------- */

giii_boot_decision_t giii_boot_decide(const giii_boot_inputs_t *in)
{
    if (in->update_trial && in->settings_corrupt) {
        /* the new OS cannot use what the old one left: do not commit it, go back */
        return (giii_boot_decision_t){false, true, "the new OS could not read the settings"};
    }
    if (in->safe_requested) {
        return (giii_boot_decision_t){true, false, "safe mode requested with the power key"};
    }
    if (in->failed_boots >= GIII_BOOT_SAFE_AFTER && !in->update_trial) {
        /* a trial is the bootloader's business: it rolls back on its own */
        return (giii_boot_decision_t){true, false, "the OS did not start properly several times"};
    }
    if (in->settings_corrupt) {
        return (giii_boot_decision_t){true, false, "the OS settings could not be read"};
    }
    return (giii_boot_decision_t){false, false, ""};
}
