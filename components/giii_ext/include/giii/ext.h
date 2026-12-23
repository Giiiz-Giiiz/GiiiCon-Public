/*
 * Extension points (#25): what packages other than apps may add to the device's behaviour.
 *
 *   home.widget        a small live surface on Home (pet, clock, music controls)
 *   launcher.provider  a replacement Home / launcher (trial, then kept; the built-in shell
 *                      takes over on a crash, a stall, a missing SD card or in safe mode)
 *   settings.page      an app's own page under Settings > Extensions
 *   file.viewer        opens files of given types
 *   share.target       receives what another app shares (giii.share)
 *   input.method       text input (a keyboard / conversion provider)
 *   background.job     periodic work within a budget (#18's jobs)
 *
 * A package declares its contributions in contributes.json; the code is an ordinary Lua or
 * WASM app of the package (or of a widget package), started by the OS for that purpose.
 * Themes change the look (#23), profiles the settings (#24); contributions add behaviour.
 *
 * contributes.json, schema 1:
 *   {"schema": 1, "contributes": [
 *     {"point": "home.widget", "id": "pet", "name": {"ja": "...", "en": "..."},
 *      "size": "1x1" | "2x1", "fps": 1..4, "entry": "widget.lua"},
 *     {"point": "share.target" | "file.viewer", "id": "view", "types": ["image/bmp", ...]},
 *     {"point": "settings.page", "id": "prefs", "name": {...}},
 *     {"point": "launcher.provider", "id": "grid", "name": {...}},
 *     {"point": "input.method", "id": "kana", "languages": ["ja"]},
 *     {"point": "background.job", "id": "feed", "every_s": 300..86400}]}
 *
 * Contributions get handles (index + generation): updating or removing the package bumps the
 * generation, so callbacks and UI entries of the old version stop matching.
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

#define GIII_EXT_MAX 32 /* contributions on the device */
#define GIII_EXT_PER_PKG 8
#define GIII_EXT_TYPES 4 /* types per viewer / share target */
#define GIII_EXT_JSON_MAX 4096
#define GIII_EXT_FAILS_TO_DISABLE 3

typedef enum {
    GIII_EP_HOME_WIDGET = 0,
    GIII_EP_LAUNCHER,
    GIII_EP_SETTINGS_PAGE,
    GIII_EP_FILE_VIEWER,
    GIII_EP_SHARE_TARGET,
    GIII_EP_INPUT_METHOD,
    GIII_EP_BACKGROUND_JOB,
    GIII_EP_COUNT
} giii_ext_point_t;

/* What an extension point is: its contract, versioned. */
typedef struct {
    const char *id;           /* "home.widget" */
    uint16_t api;             /* contract version; a contribution for a newer one is refused */
    uint32_t mem_max;         /* budget of one contribution's app instance */
    uint8_t fps_max;          /* ticks per second (widgets) */
    bool runs_visible_only;   /* stopped or slowed down when not on screen */
    uint32_t forbidden_perms; /* permissions an instance of this point never gets */
} giii_ext_point_info_t;

const giii_ext_point_info_t *giii_ext_point(uint8_t point);
/* What an instance started for `point` may use of what its package was granted. */
uint32_t giii_ext_allowed_perms(uint8_t point, uint32_t granted);
int giii_ext_point_find(const char *id);

typedef struct {
    uint16_t idx;
    uint16_t gen;
} giii_ext_handle_t;

typedef struct {
    bool used;
    uint16_t gen;
    uint8_t point;
    char pkg[65]; /* the package it comes from */
    char id[33];  /* unique within the package */
    char name_ja[48], name_en[48];
    char entry[64]; /* "" = the package's own entry */
    char types[GIII_EXT_TYPES][32];
    uint8_t ntypes;
    uint8_t w, h; /* widget size in cells (1x1 = 96x64 px) */
    uint8_t fps;
    uint32_t every_s;
    char languages[2][8];
    int8_t priority; /* among candidates for the same type: higher first */
    bool disabled;   /* by the owner, or after GIII_EXT_FAILS_TO_DISABLE failures */
    uint8_t fails;
    char why[64]; /* why it was disabled automatically */
} giii_ext_t;

/* The owner's choices, persisted. */
typedef struct {
    char disabled[GIII_EXT_MAX][100]; /* "pkg/id" */
    uint8_t ndisabled;
    char defaults[8][2][100]; /* type -> "pkg/id" chosen as the default viewer / target */
    uint8_t ndefaults;
    char launcher[100];         /* "pkg/id", "" = built-in */
    char launcher_pending[100]; /* on trial (a power cut before it was kept: back) */
} giii_ext_prefs_t;

typedef struct {
    giii_ext_t ext[GIII_EXT_MAX];
    giii_ext_prefs_t prefs;
    giii_saves_t *store;
    uint32_t generation; /* any change */
    int64_t launcher_try_until;
    bool safe_mode; /* no launcher, widgets or jobs from packages */
} giii_ext_registry_t;

void giii_ext_init(giii_ext_registry_t *r, giii_saves_t *store, bool safe_mode);
/* Reads the owner's choices; a launcher left on trial comes back as built-in. */
giii_err_t giii_ext_load(giii_ext_registry_t *r, bool *reverted);
/* A package's contributes.json. Replaces what that package contributed before (update):
 * the old handles go stale. */
giii_err_t giii_ext_add_package(giii_ext_registry_t *r, const char *pkg, const char *json,
                                size_t len, char *why, size_t why_len);
/* Uninstall: every contribution of `pkg` goes (handles go stale, defaults are dropped). */
void giii_ext_remove_package(giii_ext_registry_t *r, const char *pkg);
bool giii_ext_valid(const giii_ext_registry_t *r, giii_ext_handle_t h);
const giii_ext_t *giii_ext_get(const giii_ext_registry_t *r, giii_ext_handle_t h);
/* i-th contribution to `point` (enabled only when `enabled_only`). */
bool giii_ext_nth(const giii_ext_registry_t *r, uint8_t point, uint32_t i, bool enabled_only,
                  giii_ext_handle_t *out);
giii_err_t giii_ext_set_enabled(giii_ext_registry_t *r, giii_ext_handle_t h, bool on);
/* The app of `h` failed (crash, budget, stall): the third time it is disabled. */
void giii_ext_failed(giii_ext_registry_t *r, giii_ext_handle_t h, const char *why);
void giii_ext_ok(giii_ext_registry_t *r, giii_ext_handle_t h);

/* --- intents: viewers and share targets ---------------------------------------------------- */

/* Candidates for `type` ("image/bmp"; a contribution type "image/ + *" matches any image), the
 * owner's default first, then by priority. Returns how many. */
uint8_t giii_ext_candidates(const giii_ext_registry_t *r, uint8_t point, const char *type,
                            giii_ext_handle_t *out, uint8_t max);
giii_err_t giii_ext_set_default(giii_ext_registry_t *r, const char *type, giii_ext_handle_t h);
/* The default for `type`, if the owner chose one that is still there. */
bool giii_ext_default(const giii_ext_registry_t *r, const char *type, giii_ext_handle_t *out);

/* --- the replacement shell ------------------------------------------------------------------- */

giii_err_t giii_ext_launcher_try(giii_ext_registry_t *r, giii_ext_handle_t h, int64_t now_us);
giii_err_t giii_ext_launcher_keep(giii_ext_registry_t *r);
/* Back to the built-in shell (on trial: undo; kept: the owner or a failure turned it off). */
void giii_ext_launcher_off(giii_ext_registry_t *r, const char *why);
/* The launcher to show at HOME, if any (none in safe mode or while it failed). */
bool giii_ext_launcher(const giii_ext_registry_t *r, giii_ext_handle_t *out);
/* A trial not kept in time: built-in again. Returns true when it reverted. */
bool giii_ext_tick(giii_ext_registry_t *r, int64_t now_us);

/* --- the widget host ------------------------------------------------------------------------ */

#define GIII_WIDGETS_MAX 4
#define GIII_WIDGET_CELL_W 96
#define GIII_WIDGET_CELL_H 64

/* How the host starts and talks to a contribution's app (the glue: supervisor + runtime). */
typedef struct {
    /* start the app of `h` drawing into `canvas_px` (w x h RGB565); returns its owner id */
    giii_err_t (*start)(void *ctx, giii_ext_handle_t h, uint16_t *px, int16_t w, int16_t hgt,
                        uint32_t *owner);
    void (*stop)(void *ctx, uint32_t owner);
    giii_err_t (*post)(void *ctx, uint32_t owner, uint16_t type, int32_t a, int32_t b);
    /* still running? false with `why` when it ended (crash, budget, exit) */
    bool (*alive)(void *ctx, uint32_t owner, char *why, size_t why_len);
    void *ctx;
} giii_widget_ops_t;

typedef struct {
    uint16_t *px;
    int64_t next_tick;
    int64_t retry_at;
    uint32_t owner; /* 0 = not running */
    int16_t w, hgt;
    giii_ext_handle_t h;
    bool suspended;
} giii_widget_slot_t;

typedef struct {
    giii_ext_registry_t *reg;
    giii_widget_ops_t ops;
    giii_widget_slot_t slot[GIII_WIDGETS_MAX];
    uint8_t n;
    bool visible;
    uint32_t reg_gen;
    uint32_t dropped_events; /* ticks not delivered because a widget's queue was full */
} giii_widgets_t;

void giii_widgets_init(giii_widgets_t *w, giii_ext_registry_t *reg, const giii_widget_ops_t *ops);
/* Which widgets Home shows, in order ("pkg/id"; #24's home.widgets); NULL: every enabled one. */
void giii_widgets_set(giii_widgets_t *w, const char *const *ids, uint8_t n);
/* home.widgets: the packages whose widgets come first, in this order ("a,b"); every other
 * enabled widget follows in registry order, so a new one still shows. NULL / "": registry
 * order. */
void giii_widgets_order(giii_widgets_t *w, const char *pkgs);
/* Where the widget of handle h is on Home (-1: not shown). */
int giii_widgets_pos(const giii_widgets_t *w, giii_ext_handle_t h);
/* The home.widgets value ("a,b,…") that moves h's package one place up on Home. */
giii_err_t giii_widgets_up(const giii_widgets_t *w, giii_ext_handle_t h, char *pkgs, size_t cap);
/* Home on screen or not: off screen, widgets get SUSPEND and no ticks. */
void giii_widgets_visible(giii_widgets_t *w, bool on, int64_t now_us);
/* Starts, ticks at each widget's rate, notices failures (restart later, disable the third
 * time), drops what was removed. */
void giii_widgets_tick(giii_widgets_t *w, int64_t now_us);
void giii_widgets_stop_all(giii_widgets_t *w);
/* A tap inside widget i, in its own coordinates. */
giii_err_t giii_widgets_tap(giii_widgets_t *w, uint8_t i, int16_t x, int16_t y);

#ifdef __cplusplus
}
#endif
