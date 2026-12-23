/*
 * OS updates (#28) against an in-memory flash that behaves like the ESP-IDF bootloader
 * with app rollback: a slot made the boot slot is NEW; the bootloader turns NEW into
 * PENDING when it starts it, and a PENDING slot it finds at the next start (no commit
 * happened) becomes INVALID and the other slot starts. Power cuts are injected at every
 * flash and record operation.
 */
#include <monocypher-ed25519.h>

#include "giii/ota/dev_key.h"
#include "giii/ota/ota.h"
#include "giii/storage/memfs.h"
#include "giii/storage/save.h"
#include "giii_test.h"

#define SLOT_SIZE 4096

typedef struct {
    uint8_t data[2][SLOT_SIZE];
    uint8_t st[2];
    int boot;
    int running;
    uint8_t rec[sizeof(giii_ota_record_t)];
    bool have_rec;
    long ops;
    long cut_at; /* the power goes before this operation; -1: never */
    bool dead;
    int cuts;
    bool flip_on_write; /* the flash stores a different byte than it was given */
    long writes;        /* begin + write calls */
} fake_t;

static bool op(fake_t *f)
{
    if (f->dead || (f->cut_at >= 0 && f->ops >= f->cut_at)) {
        f->cuts += f->dead ? 0 : 1;
        f->dead = true;
        return false;
    }
    f->ops++;
    return true;
}

static int f_running(void *c)
{
    return ((fake_t *)c)->running;
}
static int f_boot(void *c)
{
    return ((fake_t *)c)->boot;
}
static uint8_t f_state(void *c, int s)
{
    return ((fake_t *)c)->st[s];
}
static uint32_t f_size(void *c, int s)
{
    (void)c;
    (void)s;
    return SLOT_SIZE;
}
static giii_err_t f_begin(void *c, int s, uint32_t len)
{
    fake_t *f = c;
    if (s == f->running || len > SLOT_SIZE || !op(f)) {
        return GIII_ERR_IO;
    }
    f->writes++;
    memset(f->data[s], 0xff, SLOT_SIZE);
    f->st[s] = GIII_OTA_SLOT_EMPTY;
    return GIII_OK;
}
static giii_err_t f_write(void *c, int s, uint32_t off, const void *d, size_t len)
{
    fake_t *f = c;
    if (s == f->running || off + len > SLOT_SIZE || !op(f)) {
        return GIII_ERR_IO;
    }
    f->writes++;
    memcpy(f->data[s] + off, d, len);
    if (f->flip_on_write && len > 0) {
        f->data[s][off] ^= 0x01;
    }
    return GIII_OK;
}
static giii_err_t f_read(void *c, int s, uint32_t off, void *d, size_t len)
{
    fake_t *f = c;
    if (f->dead || off + len > SLOT_SIZE) {
        return GIII_ERR_IO;
    }
    memcpy(d, f->data[s] + off, len);
    return GIII_OK;
}
static giii_err_t f_set_boot(void *c, int s)
{
    fake_t *f = c;
    if (!op(f)) {
        return GIII_ERR_IO;
    }
    f->st[s] = GIII_OTA_SLOT_NEW;
    f->boot = s;
    return GIII_OK;
}
static giii_err_t f_mark_valid(void *c)
{
    fake_t *f = c;
    if (!op(f)) {
        return GIII_ERR_IO;
    }
    f->st[f->running] = GIII_OTA_SLOT_VALID;
    return GIII_OK;
}
static giii_err_t f_load(void *c, void *rec, size_t len)
{
    fake_t *f = c;
    if (!f->have_rec || len != sizeof(f->rec)) {
        return GIII_ERR_NOT_FOUND;
    }
    memcpy(rec, f->rec, len);
    return GIII_OK;
}
static giii_err_t f_save(void *c, const void *rec, size_t len)
{
    fake_t *f = c; /* atomic, like an NVS commit */
    if (len != sizeof(f->rec) || !op(f)) {
        return GIII_ERR_IO;
    }
    memcpy(f->rec, rec, len);
    f->have_rec = true;
    return GIII_OK;
}

static fake_t fk;
static const giii_ota_flash_t flash = {f_running,    f_boot,  f_state, f_size,
                                       f_begin,      f_write, f_read,  f_set_boot,
                                       f_mark_valid, f_load,  f_save,  &fk};

/* what each slot's OS is (the test knows what it wrote) */
static char slot_version[2][25];
static uint32_t slot_security[2];

static void fresh_device(void)
{
    memset(&fk, 0, sizeof(fk));
    fk.cut_at = -1;
    fk.st[0] = GIII_OTA_SLOT_VALID;
    snprintf(slot_version[0], sizeof(slot_version[0]), "0.1.0");
    slot_security[0] = 1;
    slot_version[1][0] = '\0';
    slot_security[1] = 0;
}

/* the reset button: the bootloader picks a slot, then the OS starts its OTA module */
static void bootloader(void)
{
    if (fk.dead) { /* the power comes back */
        fk.dead = false;
        fk.cut_at = -1;
    }
    int b = fk.boot;
    if (fk.st[b] == GIII_OTA_SLOT_PENDING || fk.st[b] == GIII_OTA_SLOT_INVALID ||
        fk.st[b] == GIII_OTA_SLOT_EMPTY) {
        if (fk.st[b] == GIII_OTA_SLOT_PENDING) {
            fk.st[b] = GIII_OTA_SLOT_INVALID; /* never committed: roll back */
        }
        b = 1 - b;
        fk.boot = b;
    }
    if (fk.st[b] == GIII_OTA_SLOT_NEW) {
        fk.st[b] = GIII_OTA_SLOT_PENDING;
    }
    fk.running = b;
}

static giii_ota_keyring_t ring;
static uint8_t sk_official[64], pk_official[32], sk_other[64], pk_other[32];

static void keys(void)
{
    uint8_t seed[32];
    memset(seed, 0x51, sizeof(seed)); /* test keys from fixed seeds, never real ones */
    crypto_ed25519_key_pair(sk_official, pk_official, seed);
    memset(seed, 0x52, sizeof(seed));
    crypto_ed25519_key_pair(sk_other, pk_other, seed);
    memset(&ring, 0, sizeof(ring));
    CHECK(giii_ota_keyring_add(&ring, pk_official, GIII_OTA_KEY_OFFICIAL) == GIII_OK);
}

static giii_ota_policy_t policy_for_running(void)
{
    giii_ota_policy_t p = {.board = "m5stack-cores3",
                           .version = slot_version[fk.running],
                           .security_floor = slot_security[fk.running],
                           .settings_schema = 1,
                           .slot_size = SLOT_SIZE,
                           .allow_older = false,
                           .keys = &ring};
    return p;
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void wr32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

typedef struct {
    const char *board;
    const char *version;
    uint32_t security;
    uint32_t schema;
    uint32_t len;
    const uint8_t *sk;
    const uint8_t *pk;
    uint16_t header_len;
} img_spec_t;

static uint8_t image[GIII_OTA_HEADER_LEN + SLOT_SIZE + 64];

static size_t make_image(img_spec_t s)
{
    memset(image, 0, GIII_OTA_HEADER_LEN);
    memcpy(image, "GOS1", 4);
    wr16(image + 4, s.header_len != 0 ? s.header_len : GIII_OTA_HEADER_LEN);
    snprintf((char *)image + 8, 32, "%s", s.board != NULL ? s.board : "m5stack-cores3");
    snprintf((char *)image + 40, 24, "%s", s.version);
    wr32(image + 64, s.security);
    wr32(image + 68, s.schema);
    wr32(image + 72, s.len);
    for (uint32_t i = 0; i < s.len && i < SLOT_SIZE + 64; i++) {
        image[GIII_OTA_HEADER_LEN + i] = (uint8_t)(i * 7 + s.security);
    }
    uint32_t hashed = s.len < SLOT_SIZE + 64 ? s.len : SLOT_SIZE + 64;
    giii_sha256(image + GIII_OTA_HEADER_LEN, hashed, image + 76);
    snprintf((char *)image + 108, 32, "test-%s", s.version);
    giii_ota_key_id(s.pk != NULL ? s.pk : pk_official, image + 140);
    crypto_ed25519_sign(image + 160, s.sk != NULL ? s.sk : sk_official, image, 160);
    return GIII_OTA_HEADER_LEN + hashed;
}

static giii_ota_t ota;

static void start_os(void)
{
    giii_ota_policy_t p = policy_for_running();
    CHECK(giii_ota_init(&ota, &flash, &p) == GIII_OK);
}

/* stream an image in uneven chunks, as USB would */
static giii_err_t send_image(size_t len, char *why, size_t why_len)
{
    giii_err_t err = giii_ota_begin(&ota);
    if (err != GIII_OK) {
        return err;
    }
    size_t off = 0, chunk = 1;
    while (off < len) {
        size_t n = len - off < chunk ? len - off : chunk;
        err = giii_ota_feed(&ota, image + off, n, why, why_len);
        if (err != GIII_OK) {
            return err;
        }
        off += n;
        chunk = chunk * 3 + 17;
    }
    return giii_ota_finish(&ota, why, why_len);
}

static void install_new_slot_meta(const char *version, uint32_t security)
{
    int s = 1 - fk.running;
    snprintf(slot_version[s], sizeof(slot_version[s]), "%s", version);
    slot_security[s] = security;
}

static void test_update_commit(void)
{
    fresh_device();
    keys();
    bootloader();
    start_os();
    CHECK(ota.rec.phase == GIII_OTA_IDLE && fk.running == 0);
    char why[160] = "";
    size_t n =
        make_image((img_spec_t){.version = "0.2.0", .security = 2, .schema = 2, .len = 3000});
    install_new_slot_meta("0.2.0", 2);
    CHECK(send_image(n, why, sizeof(why)) == GIII_OK);
    CHECK(ota.rec.phase == GIII_OTA_REBOOT && fk.boot == 1 && fk.st[1] == GIII_OTA_SLOT_NEW);
    CHECK(memcmp(fk.data[1], image + GIII_OTA_HEADER_LEN, 3000) == 0);
    CHECK(fk.running == 0 && fk.st[0] == GIII_OTA_SLOT_VALID); /* still running the old OS */

    bootloader();
    start_os();
    CHECK(fk.running == 1 && ota.rec.phase == GIII_OTA_TRIAL && ota.rec.boots == 1);
    CHECK(giii_ota_begin(&ota) == GIII_ERR_BUSY); /* a trial must end first */
    CHECK(giii_ota_commit(&ota) == GIII_OK);
    CHECK(fk.st[1] == GIII_OTA_SLOT_VALID && ota.rec.phase == GIII_OTA_COMMITTED);
    CHECK(ota.rec.security_floor == 2);
    CHECK(strcmp(ota.rec.from_version, "0.1.0") == 0 && strcmp(ota.rec.version, "0.2.0") == 0);

    bootloader();
    start_os();
    CHECK(fk.running == 1 && ota.rec.phase == GIII_OTA_COMMITTED);
    CHECK(giii_ota_commit(&ota) == GIII_ERR_STATE);

    /* the floor is the device's: security version 1 can never come back */
    n = make_image((img_spec_t){.version = "0.3.0", .security = 1, .schema = 2, .len = 100});
    CHECK(send_image(n, why, sizeof(why)) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "security version 1 is below 2");
}

static void test_trial_without_commit_rolls_back(void)
{
    fresh_device();
    keys();
    bootloader();
    start_os();
    char why[160];
    size_t n =
        make_image((img_spec_t){.version = "0.2.0", .security = 2, .schema = 1, .len = 2000});
    install_new_slot_meta("0.2.0", 2);
    CHECK(send_image(n, why, sizeof(why)) == GIII_OK);
    bootloader();
    start_os();
    CHECK(ota.rec.phase == GIII_OTA_TRIAL);
    /* the new OS crashes before its health check */
    bootloader();
    start_os();
    CHECK(fk.running == 0 && fk.st[1] == GIII_OTA_SLOT_INVALID);
    CHECK(ota.rec.phase == GIII_OTA_ROLLED_BACK);
    CHECK_CONTAINS(ota.rec.why, "previous OS runs again");
    CHECK(ota.rec.security_floor == 1); /* not raised: the new OS never committed */
    /* the owner can try again */
    install_new_slot_meta("0.2.0", 2);
    CHECK(send_image(n, why, sizeof(why)) == GIII_OK);
    bootloader();
    start_os();
    CHECK(fk.running == 1 && ota.rec.phase == GIII_OTA_TRIAL);
    CHECK(giii_ota_commit(&ota) == GIII_OK);
}

/*
 * The core guarantee: lose power before ANY operation of an update (write, record,
 * boot switch, commit) and the device starts a valid OS, the old one or the new one,
 * and knows which.
 */
static void test_power_cut_everywhere(void)
{
    keys();
    char why[160];
    size_t n =
        make_image((img_spec_t){.version = "0.2.0", .security = 3, .schema = 1, .len = 2500});
    /* count the operations of a clean run */
    fresh_device();
    bootloader();
    start_os();
    long base = fk.ops;
    install_new_slot_meta("0.2.0", 3);
    CHECK(send_image(n, why, sizeof(why)) == GIII_OK);
    bootloader();
    start_os();
    CHECK(giii_ota_commit(&ota) == GIII_OK);
    long total = fk.ops - base;
    CHECK(total > 10);

    int saw_old = 0, saw_new = 0;
    for (long cut = 0; cut <= total + 2; cut++) {
        fresh_device();
        bootloader();
        start_os();
        fk.cut_at = fk.ops + cut; /* counts on across the restart into the trial */
        install_new_slot_meta("0.2.0", 3);
        if (send_image(n, why, sizeof(why)) == GIII_OK) {
            bootloader();
            start_os();
            if (ota.rec.phase == GIII_OTA_TRIAL) {
                (void)giii_ota_commit(&ota);
            }
        }
        CHECK(fk.cuts == (cut < total ? 1 : 0));
        /* the power comes back: up to two starts until the device settles */
        for (int b = 0; b < 2; b++) {
            bootloader();
            start_os();
            if (ota.rec.phase == GIII_OTA_TRIAL) {
                CHECK(giii_ota_commit(&ota) == GIII_OK); /* healthy */
            }
        }
        CHECK(fk.st[fk.running] == GIII_OTA_SLOT_VALID);
        bool is_new = fk.running == 1;
        if (is_new) {
            saw_new++;
            CHECK(ota.rec.phase == GIII_OTA_COMMITTED && ota.rec.security_floor == 3);
            CHECK(memcmp(fk.data[1], image + GIII_OTA_HEADER_LEN, 2500) == 0);
        } else {
            saw_old++;
            CHECK(ota.rec.phase == GIII_OTA_IDLE || ota.rec.phase == GIII_OTA_ROLLED_BACK);
            CHECK(ota.rec.security_floor == 1);
            /* and the update can be sent again */
            install_new_slot_meta("0.2.0", 3);
            CHECK(send_image(n, why, sizeof(why)) == GIII_OK);
            bootloader();
            start_os();
            CHECK(ota.rec.phase == GIII_OTA_TRIAL && giii_ota_commit(&ota) == GIII_OK);
        }
    }
    CHECK(saw_old > 0 && saw_new > 0);
}

static void expect_refused(img_spec_t s, giii_err_t want, const char *msg)
{
    fresh_device();
    bootloader();
    start_os();
    char why[200] = "";
    size_t n = make_image(s);
    CHECK(send_image(n, why, sizeof(why)) == want);
    CHECK_CONTAINS(why, msg);
    CHECK(fk.writes == 0); /* refused before a byte was written */
    CHECK(fk.boot == 0 && fk.st[0] == GIII_OTA_SLOT_VALID);
}

static void test_refusals(void)
{
    keys();
    expect_refused(
        (img_spec_t){
            .board = "m5stack-core2", .version = "0.2.0", .security = 1, .schema = 1, .len = 10},
        GIII_ERR_INCOMPATIBLE, "for board m5stack-core2; this device is m5stack-cores3");
    expect_refused((img_spec_t){.version = "0.2.0",
                                .security = 1,
                                .schema = 1,
                                .len = 10,
                                .sk = sk_other,
                                .pk = pk_other},
                   GIII_ERR_DENIED, "a key this device does not know");
    expect_refused((img_spec_t){.version = "0.2.0", .security = 0, .schema = 1, .len = 10},
                   GIII_ERR_DENIED, "security version 0 is below 1");
    expect_refused((img_spec_t){.version = "0.0.9", .security = 1, .schema = 1, .len = 10},
                   GIII_ERR_DENIED, "older than the running 0.1.0");
    expect_refused(
        (img_spec_t){.version = "0.2.0", .security = 1, .schema = 1, .len = SLOT_SIZE + 1},
        GIII_ERR_NO_SPACE, "does not fit");
    expect_refused((img_spec_t){.version = "0.2.0", .security = 1, .schema = 0, .len = 10},
                   GIII_ERR_INCOMPATIBLE, "without a settings schema");
    expect_refused(
        (img_spec_t){.version = "0.2.0", .security = 1, .schema = 1, .len = 10, .header_len = 256},
        GIII_ERR_INCOMPATIBLE, "unknown format");

    /* a signed byte altered after signing */
    fresh_device();
    bootloader();
    start_os();
    char why[200] = "";
    size_t n = make_image((img_spec_t){.version = "0.2.0", .security = 1, .schema = 1, .len = 10});
    image[44] ^= 0x01;
    CHECK(send_image(n, why, sizeof(why)) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "the signature does not match");
    CHECK(fk.writes == 0);

    /* not an image at all */
    memset(image, 'x', GIII_OTA_HEADER_LEN);
    CHECK(send_image(GIII_OTA_HEADER_LEN, why, sizeof(why)) == GIII_ERR_CORRUPT);

    /* a revoked key */
    uint8_t id[8];
    giii_ota_key_id(pk_official, id);
    CHECK(giii_ota_keyring_revoke(&ring, id) == GIII_OK);
    CHECK(giii_ota_keyring_add(&ring, pk_official, GIII_OTA_KEY_OFFICIAL) == GIII_ERR_DENIED);
    n = make_image((img_spec_t){.version = "0.2.0", .security = 1, .schema = 1, .len = 10});
    CHECK(send_image(n, why, sizeof(why)) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "revoked key");
    keys();

    /* the owner's own key, after the owner added it */
    CHECK(giii_ota_keyring_add(&ring, pk_other, GIII_OTA_KEY_OWNER) == GIII_OK);
    CHECK(giii_ota_keyring_add(&ring, pk_other, GIII_OTA_KEY_OWNER) == GIII_ERR_EXISTS);
    n = make_image((img_spec_t){
        .version = "0.2.0", .security = 1, .schema = 1, .len = 10, .sk = sk_other, .pk = pk_other});
    CHECK(send_image(n, why, sizeof(why)) == GIII_OK);
    CHECK(ota.hdr.key_kind == GIII_OTA_KEY_OWNER);
    keys();

    /* the owner chose to go back to an older version (same security floor) */
    fresh_device();
    bootloader();
    giii_ota_policy_t p = policy_for_running();
    p.allow_older = true;
    CHECK(giii_ota_init(&ota, &flash, &p) == GIII_OK);
    n = make_image((img_spec_t){.version = "0.0.9", .security = 1, .schema = 1, .len = 10});
    CHECK(send_image(n, why, sizeof(why)) == GIII_OK);
}

static void test_bad_payload(void)
{
    keys();
    char why[200] = "";
    /* the payload does not match the signed hash: the boot slot stays */
    fresh_device();
    bootloader();
    start_os();
    size_t n = make_image((img_spec_t){.version = "0.2.0", .security = 1, .schema = 1, .len = 500});
    image[GIII_OTA_HEADER_LEN + 100] ^= 0xff;
    CHECK(send_image(n, why, sizeof(why)) == GIII_ERR_CORRUPT);
    CHECK_CONTAINS(why, "does not match its signed hash");
    CHECK(fk.boot == 0 && ota.rec.phase == GIII_OTA_IDLE);

    /* the flash stores something else than it was given */
    fresh_device();
    bootloader();
    start_os();
    fk.flip_on_write = true;
    n = make_image((img_spec_t){.version = "0.2.0", .security = 1, .schema = 1, .len = 500});
    CHECK(send_image(n, why, sizeof(why)) == GIII_ERR_CORRUPT);
    CHECK_CONTAINS(why, "the flash does not hold what was written");
    CHECK(fk.boot == 0);

    /* more data than announced, and too little */
    fresh_device();
    bootloader();
    start_os();
    n = make_image((img_spec_t){.version = "0.2.0", .security = 1, .schema = 1, .len = 500});
    CHECK(giii_ota_begin(&ota) == GIII_OK);
    CHECK(giii_ota_feed(&ota, image, n, why, sizeof(why)) == GIII_OK);
    CHECK(giii_ota_feed(&ota, image, 1, why, sizeof(why)) == GIII_ERR_CORRUPT);
    giii_ota_abort(&ota);
    CHECK(ota.rec.phase == GIII_OTA_IDLE);
    CHECK(giii_ota_begin(&ota) == GIII_OK);
    CHECK(giii_ota_feed(&ota, image, n - 1, why, sizeof(why)) == GIII_OK);
    CHECK(giii_ota_finish(&ota, why, sizeof(why)) == GIII_ERR_STATE);
    CHECK_CONTAINS(why, "incomplete (499 of 500 bytes)");
    CHECK(fk.boot == 0);
}

static void test_header_corruption(void)
{
    keys();
    fresh_device();
    bootloader();
    giii_ota_policy_t p = policy_for_running();
    (void)make_image((img_spec_t){.version = "0.2.0", .security = 1, .schema = 1, .len = 10});
    giii_ota_header_t h;
    char why[200];
    CHECK(giii_ota_parse_header(image, GIII_OTA_HEADER_LEN, &p, &h, why, sizeof(why)) == GIII_OK);
    CHECK(strcmp(h.version, "0.2.0") == 0 && h.image_len == 10);
    /* every byte of the signed part, and the signature, matters */
    for (size_t i = 0; i < GIII_OTA_HEADER_LEN; i++) {
        for (int bit = 0; bit < 8; bit += 3) {
            image[i] ^= (uint8_t)(1u << bit);
            CHECK(giii_ota_parse_header(image, GIII_OTA_HEADER_LEN, &p, &h, why, sizeof(why)) !=
                  GIII_OK);
            image[i] ^= (uint8_t)(1u << bit);
        }
    }
    CHECK(giii_ota_parse_header(image, GIII_OTA_HEADER_LEN - 1, &p, &h, why, sizeof(why)) ==
          GIII_ERR_CORRUPT);
}

static void test_semver(void)
{
    CHECK(giii_ota_semver_cmp("0.1.0", "0.1.0") == 0);
    CHECK(giii_ota_semver_cmp("0.1.0", "0.2.0") < 0);
    CHECK(giii_ota_semver_cmp("1.0.0", "0.99.99") > 0);
    CHECK(giii_ota_semver_cmp("0.10.0", "0.9.0") > 0);
    CHECK(giii_ota_semver_cmp("1.2.3-rc1", "1.2.3") == 0);
    CHECK(giii_ota_semver_cmp("1", "1.0.0") == 0);
}

static void test_boot_decide(void)
{
    giii_boot_inputs_t in = {0};
    CHECK(!giii_boot_decide(&in).safe_mode);
    in.failed_boots = GIII_BOOT_SAFE_AFTER - 1;
    CHECK(!giii_boot_decide(&in).safe_mode);
    in.failed_boots = GIII_BOOT_SAFE_AFTER;
    CHECK(giii_boot_decide(&in).safe_mode);
    CHECK_CONTAINS(giii_boot_decide(&in).why, "several times");
    in.update_trial = true; /* the bootloader rolls a trial back on its own */
    CHECK(!giii_boot_decide(&in).safe_mode);
    in = (giii_boot_inputs_t){.safe_requested = true};
    CHECK(giii_boot_decide(&in).safe_mode);
    CHECK_CONTAINS(giii_boot_decide(&in).why, "power key");
    in = (giii_boot_inputs_t){.settings_corrupt = true};
    CHECK(giii_boot_decide(&in).safe_mode && !giii_boot_decide(&in).rollback);
    in.update_trial = true; /* a new OS that cannot read the settings goes back */
    CHECK(giii_boot_decide(&in).rollback && !giii_boot_decide(&in).safe_mode);
}

/* a newer OS wrote settings schema 2; after a rollback the older OS reads schema 1 */
static void test_settings_after_rollback(void)
{
    giii_memfs_t mem;
    giii_fs_t fs;
    giii_saves_t saves;
    giii_memfs_init(&mem, &fs, 1u << 18);
    CHECK(giii_saves_init(&saves, &fs, "/data/os/.saves", 3) == GIII_OK);
    char buf[32];
    giii_save_info_t info;
    CHECK(giii_save_read_compatible(&saves, "settings", 1, buf, sizeof(buf), &info) ==
          GIII_ERR_NOT_FOUND);
    CHECK(giii_save_write(&saves, "settings", 1, "old-format", 11) == GIII_OK);
    CHECK(giii_save_write(&saves, "settings", 2, "new-format", 11) == GIII_OK);
    CHECK(giii_save_read_compatible(&saves, "settings", 2, buf, sizeof(buf), &info) == GIII_OK);
    CHECK(strcmp(buf, "new-format") == 0 && info.schema == 2);
    CHECK(giii_save_read_compatible(&saves, "settings", 1, buf, sizeof(buf), &info) == GIII_OK);
    CHECK(strcmp(buf, "old-format") == 0 && info.schema == 1);
    /* only newer generations left: this OS cannot read them */
    giii_memfs_free(&mem);
    giii_memfs_init(&mem, &fs, 1u << 18);
    CHECK(giii_saves_init(&saves, &fs, "/data/os/.saves", 3) == GIII_OK);
    CHECK(giii_save_write(&saves, "settings", 3, "future", 7) == GIII_OK);
    CHECK(giii_save_read_compatible(&saves, "settings", 1, buf, sizeof(buf), &info) ==
          GIII_ERR_INCOMPATIBLE);
    giii_memfs_free(&mem);
}

/* images made by the PC tool (`giii os pack`, tests/fixtures/ota/generate.py) */
static void test_pc_tool_images(void)
{
    static const uint8_t dev[32] = GIII_OTA_DEV_KEY;
    giii_ota_keyring_t r = {0};
    CHECK(giii_ota_keyring_add(&r, dev, GIII_OTA_KEY_DEV) == GIII_OK);
    giii_ota_policy_t p = {.board = "m5stack-cores3-lite",
                           .version = "0.1.0",
                           .security_floor = 1,
                           .settings_schema = 1,
                           .slot_size = SLOT_SIZE,
                           .keys = &r};
    static uint8_t buf[2048];
    giii_ota_header_t h;
    char why[200] = "";
    FILE *f = fopen(GIII_FIXTURES "/ota/good.gos", "rb");
    CHECK(f != NULL);
    size_t n = f != NULL ? fread(buf, 1, sizeof(buf), f) : 0;
    if (f != NULL) {
        (void)fclose(f);
    }
    CHECK(n == GIII_OTA_HEADER_LEN + 1000);
    CHECK(giii_ota_parse_header(buf, n, &p, &h, why, sizeof(why)) == GIII_OK);
    CHECK(strcmp(h.version, "0.2.0") == 0 && h.key_kind == GIII_OTA_KEY_DEV && h.image_len == 1000);
    uint8_t sha[32];
    giii_sha256(buf + GIII_OTA_HEADER_LEN, 1000, sha);
    CHECK(memcmp(sha, h.sha256, 32) == 0);
    f = fopen(GIII_FIXTURES "/ota/other-board.gos", "rb");
    CHECK(f != NULL);
    n = f != NULL ? fread(buf, 1, sizeof(buf), f) : 0;
    if (f != NULL) {
        (void)fclose(f);
    }
    CHECK(giii_ota_parse_header(buf, n, &p, &h, why, sizeof(why)) == GIII_ERR_INCOMPATIBLE);
    CHECK_CONTAINS(why, "for board m5stack-core2");
}

int main(void)
{
    RUN(test_pc_tool_images);
    RUN(test_update_commit);
    RUN(test_trial_without_commit_rolls_back);
    RUN(test_power_cut_everywhere);
    RUN(test_refusals);
    RUN(test_bad_payload);
    RUN(test_header_corruption);
    RUN(test_semver);
    RUN(test_boot_decide);
    RUN(test_settings_after_rollback);
    TEST_EXIT();
}
