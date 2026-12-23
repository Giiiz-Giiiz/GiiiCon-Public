/*
 * OS updates, rollback and safe boot (#28). Portable: the ESP-IDF backend
 * (firmware/main/ota_glue.c) wraps esp_ota_* and the bootloader's rollback; the host
 * tests use an in-memory flash that behaves like that bootloader, with power cuts
 * injected at every step.
 *
 * Image ("GOS1"), little-endian:
 *   0   magic "GOS1"            4   u16 header length (224)   6  u16 flags (0)
 *   8   board[32]               40  version[24] (semver)      64 u32 security_version
 *   68  u32 settings_schema     72  u32 image length          76 sha256[32] of the image
 *   108 build_id[32]            140 key id[8]                 148 reserved[12]
 *   160 Ed25519 signature[64] over bytes 0..159     224 the app image (.bin)
 * Signed with an OS key, never a package / publisher key (ADR-006).
 *
 * The update in stages, each safe to lose power in:
 *   receive + write the inactive slot (the running OS stays the boot slot)
 *   -> verify the slot's hash -> make it the boot slot (bootloader: pending verify)
 *   -> trial boot of the new OS -> health check -> commit (valid, rollback cancelled).
 * A reset before the commit makes the bootloader boot the previous OS, and that OS
 * reports the rollback. Images for another board, with a bad signature, an unknown
 * key, a lower security_version than this device ran, or incompatible metadata are
 * refused before a byte is written.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/crypto.h"
#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_OTA_HEADER_LEN 224
#define GIII_OTA_MAX_KEYS 8

/* --- keys ------------------------------------------------------------------------------- */

typedef enum {
    GIII_OTA_KEY_OFFICIAL = 0, /* the OS maintainers' key (built into the firmware) */
    GIII_OTA_KEY_OWNER = 1,    /* added by the device's owner (owner-open policy) */
    GIII_OTA_KEY_DEV = 2,      /* development key: only in development / hardware-test */
} giii_ota_key_kind_t;

typedef struct {
    uint8_t pub[32];
    uint8_t id[8]; /* first 8 bytes of SHA-256(pub) */
    uint8_t kind;  /* giii_ota_key_kind_t */
    bool revoked;
} giii_ota_key_t;

typedef struct {
    giii_ota_key_t keys[GIII_OTA_MAX_KEYS];
    uint8_t count;
} giii_ota_keyring_t;

void giii_ota_key_id(const uint8_t pub[32], uint8_t id[8]);
giii_err_t giii_ota_keyring_add(giii_ota_keyring_t *r, const uint8_t pub[32], uint8_t kind);
giii_err_t giii_ota_keyring_revoke(giii_ota_keyring_t *r, const uint8_t id[8]);

/* --- the image header --------------------------------------------------------------------- */

typedef struct {
    char board[33];
    char version[25];
    uint32_t security_version;
    uint32_t settings_schema;
    uint32_t image_len;
    uint8_t sha256[32];
    char build_id[33];
    uint8_t key_id[8];
    uint8_t key_kind; /* of the key that signed it */
} giii_ota_header_t;

/* What this device is and what it accepts. */
typedef struct {
    const char *board;
    const char *version;      /* running OS */
    uint32_t security_floor;  /* highest security_version this device has run */
    uint32_t settings_schema; /* of the running OS */
    uint32_t slot_size;       /* bytes of the inactive slot */
    bool allow_older;         /* owner chose to go back to an older version (same floor) */
    const giii_ota_keyring_t *keys;
} giii_ota_policy_t;

giii_err_t giii_ota_parse_header(const uint8_t *buf, size_t len, const giii_ota_policy_t *p,
                                 giii_ota_header_t *out, char *why, size_t why_len);
/* -1 / 0 / 1 for semver a < = > b (prerelease and build parts are ignored) */
int giii_ota_semver_cmp(const char *a, const char *b);

/* --- the flash backend -------------------------------------------------------------------- */

typedef enum {
    GIII_OTA_SLOT_EMPTY = 0,
    GIII_OTA_SLOT_NEW,     /* written, not booted yet */
    GIII_OTA_SLOT_PENDING, /* booted once, waiting for the health check */
    GIII_OTA_SLOT_VALID,
    GIII_OTA_SLOT_INVALID, /* failed or rolled back */
} giii_ota_slot_state_t;

typedef struct {
    int (*running)(void *ctx); /* slot the OS runs from (0 / 1) */
    int (*boot)(void *ctx);    /* slot the bootloader picks next */
    uint8_t (*state)(void *ctx, int slot);
    uint32_t (*size)(void *ctx, int slot);
    giii_err_t (*begin)(void *ctx, int slot, uint32_t len); /* erase */
    giii_err_t (*write)(void *ctx, int slot, uint32_t off, const void *data, size_t len);
    giii_err_t (*read)(void *ctx, int slot, uint32_t off, void *data, size_t len);
    giii_err_t (*set_boot)(void *ctx, int slot); /* the slot becomes NEW and boots next */
    giii_err_t (*mark_valid)(void *ctx);         /* the running slot: VALID, rollback cancelled */
    /* persistent update record (survives resets; NVS on the device) */
    giii_err_t (*load_record)(void *ctx, void *rec, size_t len);
    giii_err_t (*save_record)(void *ctx, const void *rec, size_t len);
    void *ctx;
} giii_ota_flash_t;

/* --- the update ----------------------------------------------------------------------- */

typedef enum {
    GIII_OTA_IDLE = 0,
    GIII_OTA_RECEIVING,  /* header accepted, writing the inactive slot */
    GIII_OTA_VERIFIED,   /* the slot's hash matched */
    GIII_OTA_REBOOT,     /* boot slot switched: restart to try the new OS */
    GIII_OTA_TRIAL,      /* running the new OS, before the health check */
    GIII_OTA_COMMITTED,  /* the new OS passed its health check */
    GIII_OTA_ROLLED_BACK /* the new OS did not commit: the previous one runs again */
} giii_ota_phase_t;

typedef struct {
    uint32_t magic;
    uint8_t phase; /* giii_ota_phase_t */
    int8_t slot;   /* slot being written / tried */
    int8_t from;   /* slot the update started from */
    uint8_t boots; /* boots of the new OS without a commit */
    char version[25];
    char from_version[25];
    uint32_t security_version;
    uint32_t security_floor; /* the device's anti-rollback floor (raised at commit) */
    uint32_t settings_schema;
    char why[96];
} giii_ota_record_t;

typedef struct {
    const giii_ota_flash_t *flash;
    giii_ota_policy_t policy;
    giii_ota_record_t rec;
    giii_ota_header_t hdr;
    uint8_t head[GIII_OTA_HEADER_LEN];
    uint32_t head_len;
    uint32_t written;
    giii_sha256_t sha;
} giii_ota_t;

/* Call at every boot, before anything else uses the record: finishes or reports what a
 * reset interrupted (a write that never completed, a trial that did not commit). */
giii_err_t giii_ota_init(giii_ota_t *o, const giii_ota_flash_t *flash,
                         const giii_ota_policy_t *policy);
/* Stream an image (header first). Refusals arrive before anything is written. */
giii_err_t giii_ota_begin(giii_ota_t *o);
giii_err_t giii_ota_feed(giii_ota_t *o, const uint8_t *data, size_t len, char *why, size_t why_len);
/* Re-reads the written slot, checks its hash and makes it the boot slot. */
giii_err_t giii_ota_finish(giii_ota_t *o, char *why, size_t why_len);
void giii_ota_abort(giii_ota_t *o);
/* The new OS is healthy (supervisor, storage, shell, settings migrated): commit it. */
giii_err_t giii_ota_commit(giii_ota_t *o);
const char *giii_ota_phase_name(uint8_t phase);

/* --- boot decisions --------------------------------------------------------------------- */

typedef struct {
    uint8_t failed_boots;  /* boots that did not reach "healthy" in a row */
    bool safe_requested;   /* the owner's physical request (power key at boot) */
    bool settings_corrupt; /* the OS settings could not be read */
    bool update_trial;     /* this boot is the trial of a new OS */
} giii_boot_inputs_t;

typedef struct {
    bool safe_mode; /* built-in shell only: no themes, extensions, autostart, native code */
    bool rollback;  /* a trial OS that cannot read its settings: go back to the previous OS */
    const char *why;
} giii_boot_decision_t;

#define GIII_BOOT_SAFE_AFTER 3 /* failed boots in a row */

giii_boot_decision_t giii_boot_decide(const giii_boot_inputs_t *in);

#ifdef __cplusplus
}
#endif
