/*
 * Device settings and distributable profiles (#24).
 *
 * Every setting has a descriptor: type, default, range, schema version and flags
 * (exportable, secret, device-local, needs a restart, needs a preview). The value a
 * setting has is the last of these layers that sets it:
 *
 *   factory default -> active profiles, in the order they were enabled -> the owner's own
 *   changes (user) -> this session only (session)
 *
 * Lists (favourites, widgets) merge: a layer replaces ("set"), adds to or removes from the
 * value below it. A profile is data only: unknown keys, settings this device does not have
 * (a feature, a widget, a newer schema) and values out of range are listed, not applied.
 * A profile can never touch permissions, trust roots, security / eFuse, the charger, or
 * reset the device: such a key refuses the whole profile.
 *
 * Enabling a profile: plan (a dry run: what changes, what is not supported, what the owner
 * has overridden) -> snapshot -> commit. Changes that could leave input or the screen
 * unusable (input mapping, very dim screen, controller-only, the theme) need a trial the
 * owner confirms in time, as themes (#23); a power cut during a trial or during the commit
 * returns to the snapshot. Undo returns to the state before the last change.
 *
 * Export writes only settings flagged exportable (an allow-list); secrets and values tied
 * to this unit (Wi-Fi credentials, tokens, bonding keys, device id, calibration, clock)
 * never leave it this way.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"
#include "giii/storage/save.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_SET_KEY_MAX 96
#define GIII_SET_VAL_MAX 272 /* strings and lists (up to 4 ids, comma separated) */
#define GIII_SET_LIST_MAX 4
#define GIII_SET_MAX 96           /* descriptors: OS + apps */
#define GIII_SET_MAX_PROFILES 4   /* enabled at once */
#define GIII_SET_PROFILE_ITEMS 40 /* settings in one profile */
#define GIII_SET_USER_ITEMS 64
#define GIII_SET_SESSION_ITEMS 16
#define GIII_SET_PROFILE_JSON_MAX 8192
#define GIII_SET_SCHEMA 1 /* profile.json format */
#define GIII_SET_TRY_US (15LL * 1000 * 1000)

typedef enum {
    GIII_SET_BOOL = 1,
    GIII_SET_INT = 2,
    GIII_SET_ENUM = 3,
    GIII_SET_STRING = 4, /* e.g. a package id; "" allowed */
    GIII_SET_LIST = 5,   /* up to GIII_SET_LIST_MAX package ids */
} giii_set_type_t;

/* flags */
#define GIII_SETF_EXPORTABLE 0x01u   /* may leave the device in an export */
#define GIII_SETF_SECRET 0x02u       /* never exported, never accepted from a profile */
#define GIII_SETF_DEVICE_LOCAL 0x04u /* this unit only (calibration, clock): not portable */
#define GIII_SETF_RESTART 0x08u      /* takes effect after a restart */
#define GIII_SETF_PREVIEW 0x10u      /* can make input / the screen unusable: needs a trial */
#define GIII_SETF_PACKAGE 0x20u      /* the value names installed package(s) */

typedef struct {
    char key[GIII_SET_KEY_MAX]; /* "display.brightness", "app.<id>.<name>" */
    uint8_t type;
    uint8_t flags;
    uint16_t schema;          /* version of this setting's meaning */
    int32_t def, min, max;    /* bool / int / enum (index) */
    const char *const *names; /* enum names (NULL: enum_names, for app-declared settings) */
    uint8_t nnames;
    char enum_names[8][16];
    const char *name_ptrs[8];
    char def_str[GIII_SET_VAL_MAX]; /* string / list */
    char feature[24];               /* a device feature it needs ("" none) */
    char pkg_type[12];              /* GIII_SETF_PACKAGE: "theme", "widget", "app", "profile" */
    char label_ja[48], label_en[48];
    /* value written for an older schema of this setting -> today's (NULL: none) */
    int32_t (*migrate)(uint16_t from_schema, int32_t v);
} giii_set_desc_t;

typedef struct {
    int32_t i;
    char s[GIII_SET_VAL_MAX];
} giii_set_val_t;

typedef enum {
    GIII_SET_OP_SET = 0,
    GIII_SET_OP_ADD = 1,    /* lists */
    GIII_SET_OP_REMOVE = 2, /* lists */
} giii_set_op_t;

typedef struct {
    char key[GIII_SET_KEY_MAX]; /* by name, so a saved state survives a registry change */
    uint8_t op;
    giii_set_val_t v;
} giii_set_item_t;

typedef enum {
    GIII_SL_DEFAULT = 0,
    GIII_SL_PROFILE = 1,
    GIII_SL_USER = 2,
    GIII_SL_SESSION = 3,
} giii_set_layer_t;

typedef struct {
    char key[GIII_SET_KEY_MAX];
    uint8_t status; /* giii_plan_status_t */
    char detail[48];
} giii_set_skip_t;

typedef struct {
    char id[65]; /* the profile package */
    giii_set_item_t items[GIII_SET_PROFILE_ITEMS];
    uint8_t n;
    giii_set_skip_t skipped[16]; /* what this device will not apply, and why */
    uint8_t nskipped;
    bool migrated[GIII_SET_PROFILE_ITEMS];
} giii_set_profile_t;

/* What enabling a profile would do to one setting. */
typedef enum {
    GIII_PLAN_CHANGE = 0,
    GIII_PLAN_SAME,         /* already that value */
    GIII_PLAN_OVERRIDDEN,   /* the owner's own value wins (user / session layer) */
    GIII_PLAN_UNKNOWN,      /* this OS has no such setting */
    GIII_PLAN_NO_FEATURE,   /* the device lacks what it needs */
    GIII_PLAN_NEWER,        /* written for a newer schema of the setting */
    GIII_PLAN_INVALID,      /* out of range / wrong type */
    GIII_PLAN_MISSING_PKG,  /* names a theme / widget that is not installed */
    GIII_PLAN_NOT_PORTABLE, /* secret or device-local: never from a profile */
} giii_plan_status_t;

typedef struct {
    char key[GIII_SET_KEY_MAX];
    char label[48];
    char from[48], to[48];
    uint8_t status;
    bool migrated;
    bool preview; /* this change needs the owner to confirm it works */
} giii_plan_row_t;

typedef struct {
    giii_plan_row_t rows[GIII_SET_PROFILE_ITEMS];
    uint8_t n;
    uint8_t changes, skipped;
    bool needs_trial;
    bool restart;
} giii_plan_t;

/* What the device can do (features and installed packages), asked while planning. */
typedef struct {
    bool (*has_feature)(void *ctx, const char *feature);
    bool (*has_package)(void *ctx, const char *id, const char *type);
    void *ctx;
} giii_set_env_t;

/* Persistent state (one save slot): the profiles enabled and the owner's changes, plus the
 * state before the last change (undo / the trial's way back). */
typedef struct {
    char active[GIII_SET_MAX_PROFILES][65];
    uint8_t nactive;
    giii_set_item_t user[GIII_SET_USER_ITEMS];
    uint8_t nuser;
} giii_set_state_t;

/* Reads an enabled profile's file again by id (after a restart, for undo). *json is malloc'd. */
typedef giii_err_t (*giii_set_profile_loader_t)(void *ctx, const char *id, char **json,
                                                size_t *len);

typedef struct {
    giii_set_desc_t desc[GIII_SET_MAX];
    uint16_t ndesc;
    giii_set_env_t env;
    giii_saves_t *store;     /* NULL: RAM only */
    giii_set_state_t st;     /* committed (or on trial) */
    giii_set_state_t before; /* before the last change: undo / revert */
    bool have_before;
    bool trial; /* the last change is on trial */
    int64_t trial_until;
    giii_set_profile_t prof[GIII_SET_MAX_PROFILES]; /* parsed active profiles */
    giii_set_item_t session[GIII_SET_SESSION_ITEMS];
    uint8_t nsession;
    uint32_t generation; /* bumps when any effective value may have changed */
    giii_set_profile_loader_t loader;
    void *loader_ctx;
    char dropped[96]; /* a profile that could not be read back at load (for the owner) */
} giii_settings_t;

/* --- registry ----------------------------------------------------------------------------- */

void giii_settings_init(giii_settings_t *s, const giii_set_env_t *env, giii_saves_t *store);
giii_err_t giii_settings_register(giii_settings_t *s, const giii_set_desc_t *d);
/* The OS's own settings (display, sound, input, power, shell, time, network, ...). */
void giii_settings_register_os(giii_settings_t *s);
/* An app's settings.json ({"schema":1,"settings":[{"key","type","default","min","max",
 * "values","label","exportable","secret"}]}): keys become app.<id>.<key>. */
giii_err_t giii_settings_register_app(giii_settings_t *s, const char *app_id, const char *json,
                                      size_t len, char *why, size_t why_len);
int giii_settings_find(const giii_settings_t *s, const char *key);

/* --- values -------------------------------------------------------------------------------- */

/* The effective value and the layer it comes from. */
giii_err_t giii_settings_get(const giii_settings_t *s, const char *key, giii_set_val_t *out,
                             uint8_t *layer);
int32_t giii_settings_int(const giii_settings_t *s, const char *key);
/* Text form of a value ("70", "true", "grid", "a,b"), for plans and exports. */
void giii_settings_format(const giii_set_desc_t *d, const giii_set_val_t *v, char *out, size_t cap);
/* Parses a text value for `d`; refuses out-of-range / unknown enum names. */
giii_err_t giii_settings_parse_value(const giii_set_desc_t *d, const char *text,
                                     giii_set_val_t *out, char *why, size_t why_len);
/* The owner changed a setting (Settings UI): user layer, saved. */
giii_err_t giii_settings_set_user(giii_settings_t *s, const char *key, const giii_set_val_t *v,
                                  char *why, size_t why_len);
/* Back to what the profiles / the default say. */
giii_err_t giii_settings_clear_user(giii_settings_t *s, const char *key);
giii_err_t giii_settings_set_session(giii_settings_t *s, const char *key, const giii_set_val_t *v);

/* --- profiles ------------------------------------------------------------------------------- */

/* Reads profile.json (or a legacy flat settings.json). Refuses protected keys and secrets;
 * items this device cannot apply are kept for the plan (status) but never applied. */
giii_err_t giii_settings_parse_profile(const giii_settings_t *s, const char *id, const char *json,
                                       size_t len, giii_set_profile_t *out, char *why,
                                       size_t why_len);
/* Dry run of enabling `p` (nothing changes). */
void giii_settings_plan(const giii_settings_t *s, const giii_set_profile_t *p, giii_plan_t *out);
/* Enables `p` on top of the others. With a plan that needs a trial, the change reverts by
 * itself unless giii_settings_confirm() comes before GIII_SET_TRY_US. */
giii_err_t giii_settings_enable(giii_settings_t *s, const giii_set_profile_t *p, int64_t now_us,
                                bool *trial);
giii_err_t giii_settings_disable(giii_settings_t *s, const char *id);
giii_err_t giii_settings_confirm(giii_settings_t *s);
/* Back to the state before the last change (also ends a trial). */
giii_err_t giii_settings_undo(giii_settings_t *s);
/* Trial timeout. Returns true when it reverted. */
bool giii_settings_tick(giii_settings_t *s, int64_t now_us);

/* --- persistence ------------------------------------------------------------------------------ */

/* Loads the saved state; `loader` reads an enabled profile's file again by id. A trial the
 * power cut short comes back as the state before it. */
giii_err_t giii_settings_load(giii_settings_t *s, giii_set_profile_loader_t loader, void *ctx,
                              bool *reverted);
giii_err_t giii_settings_save(giii_settings_t *s);

/* --- export --------------------------------------------------------------------------------- */

/* A profile.json of the owner's own portable settings (allow-list). Returns bytes. */
size_t giii_settings_export(const giii_settings_t *s, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
