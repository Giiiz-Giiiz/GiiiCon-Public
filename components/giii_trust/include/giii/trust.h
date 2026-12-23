/*
 * Owner trust settings, Developer Mode and privacy indicators (#6).
 *
 * GiiiCon does not gate creativity behind maker approval. What it keeps:
 *  - who a package is: (publisher key fingerprint | local project id) + package id,
 *    so an unrelated author's package with the same id never inherits trust/saves;
 *  - the owner's decisions per identity: which permission groups it may use,
 *    remembered across rebuilds/updates and only re-asked when something grows
 *    (new permission group, different key, native code, revoked trust);
 *  - visible state for camera / microphone / PC-input use that a theme cannot hide.
 *
 * Low-impact capabilities (drawing, sound output, ordinary sensors, storage in
 * the app's own area) are not permissions at all and never prompt.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "giii/core/supervisor.h"
#include "giii/storage/save.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_ORIGIN_BUILTIN = 0,     /* compiled into the firmware */
    GIII_ORIGIN_OFFICIAL = 1,    /* official index, Wi-Fi install (#19) */
    GIII_ORIGIN_SIGNED_USB = 2,  /* USB install, valid publisher signature */
    GIII_ORIGIN_LOCAL = 3,       /* USB install without signature: a local instance */
    GIII_ORIGIN_DEV_PROJECT = 4, /* Developer Mode project (CLI install / hot reload) */
} giii_origin_t;

#define GIII_TRUST_KEY_MAX 64
#define GIII_TRUST_ID_MAX 64
#define GIII_TRUST_MAX_RECORDS 48

/* Permission groups that need the owner's consent (#6: grouped, not per call). */
#define GIII_TRUST_CONSENT_GROUPS                                                                  \
    (GIII_PERM_CAMERA | GIII_PERM_MICROPHONE | GIII_PERM_NETWORK | GIII_PERM_BLUETOOTH |           \
     GIII_PERM_EXTERNAL_BUS | GIII_PERM_BACKGROUND | GIII_PERM_SHARED_FILES |                      \
     GIII_PERM_HID_OUTPUT | GIII_PERM_EXPERIMENTAL_API | GIII_PERM_NATIVE)

typedef struct {
    uint8_t origin;                   /* giii_origin_t */
    char key[GIII_TRUST_KEY_MAX + 1]; /* publisher key fingerprint, or "local:<project>" */
    char id[GIII_TRUST_ID_MAX + 1];   /* package id */
} giii_identity_t;

typedef struct {
    bool used;
    giii_identity_t who;
    uint32_t granted; /* remembered "allow" */
    uint32_t denied;  /* remembered "deny" (not asked again) */
} giii_trust_record_t;

typedef struct {
    bool developer_mode;
    bool telemetry; /* off by default; nothing in the OS sends data unless the owner enables it */
    /* Developer Mode: local projects the owner trusts wholesale (rebuilds keep trust). */
    char trusted_projects[8][GIII_TRUST_KEY_MAX + 1];
    giii_trust_record_t records[GIII_TRUST_MAX_RECORDS];
} giii_trust_state_t;

typedef enum {
    GIII_TRUST_SAME = 0,
    GIII_TRUST_NEW_PACKAGE = 1,       /* id not installed before */
    GIII_TRUST_PUBLISHER_CHANGED = 2, /* same id, different key: owner must decide explicitly */
} giii_identity_match_t;

typedef struct {
    uint32_t granted;       /* may be used now */
    uint32_t needs_consent; /* ask the owner once, as one grouped dialog */
    uint32_t denied;        /* remembered deny */
    bool native_warning;    /* show the "native code is not isolated" warning */
} giii_trust_decision_t;

typedef struct {
    giii_trust_state_t state;
    giii_saves_t *store; /* optional persistence (internal flash) */
    bool dirty;
} giii_trust_t;

void giii_trust_init(giii_trust_t *t, giii_saves_t *store);
giii_err_t giii_trust_load(giii_trust_t *t);
giii_err_t giii_trust_save(giii_trust_t *t);

giii_err_t giii_identity_make(giii_identity_t *out, giii_origin_t origin, const char *key,
                              const char *id);
bool giii_identity_equal(const giii_identity_t *a, const giii_identity_t *b);
/* Compares a candidate package with what is installed under the same id. */
giii_identity_match_t giii_identity_compare(const giii_identity_t *installed,
                                            const giii_identity_t *candidate);

/* What a package may use right now and what must be asked (one grouped prompt). */
giii_trust_decision_t giii_trust_evaluate(const giii_trust_t *t, const giii_identity_t *who,
                                          uint32_t requested);
/* Records the owner's answer for the asked groups. `remember` false = this session only. */
giii_err_t giii_trust_answer(giii_trust_t *t, const giii_identity_t *who, uint32_t asked,
                             uint32_t allowed, bool remember);
/* Revokes everything for an identity (owner action); running apps must be told via sup. */
giii_err_t giii_trust_forget(giii_trust_t *t, const giii_identity_t *who);

giii_err_t giii_trust_set_developer_mode(giii_trust_t *t, bool on);
giii_err_t giii_trust_trust_project(giii_trust_t *t, const char *project_key);
giii_err_t giii_trust_untrust_project(giii_trust_t *t, const char *project_key);

/*
 * Supervisor hook (giii_supervisor_config_t.permissions_for, ctx = giii_trust_t*):
 * grants what the owner already allowed. Groups that still need consent are
 * not granted; the system UI asks (giii_trust_evaluate) and then calls
 * giii_trust_answer + giii_sup_grant.
 */
uint32_t giii_trust_permissions_for(void *ctx, const giii_app_desc_t *desc);
giii_err_t giii_trust_identity_of(const giii_app_desc_t *desc, giii_identity_t *out);

/* Privacy indicators: services report use, the system UI shows it. */
typedef enum {
    GIII_INDICATOR_CAMERA = 0,
    GIII_INDICATOR_MICROPHONE = 1,
    GIII_INDICATOR_HID_OUTPUT = 2, /* acting as keyboard/mouse/gamepad towards a PC */
    GIII_INDICATOR_COUNT
} giii_indicator_t;

void giii_privacy_set(giii_indicator_t which, giii_owner_t owner, bool active);
bool giii_privacy_active(giii_indicator_t which, giii_owner_t *owner);
/* Clears indicators of an owner (called from the services' owner-exit hooks). */
void giii_privacy_clear_owner(giii_owner_t owner);

#ifdef __cplusplus
}
#endif
