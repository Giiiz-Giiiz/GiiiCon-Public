/*
 * Consumer shell (#22): first-run setup, Home, Library, Catalog, details,
 * Settings (display, sound, wireless, battery, language, accessibility,
 * privacy, USB, storage, diagnostics, reset, recovery), quick settings,
 * notifications, a soft keyboard and OS-owned confirmations.
 *
 * Everything it shows or changes goes through giii_shell_ops_t, so the same
 * shell runs over fake services in host tests and over the real ones on the
 * device. It draws into a canvas and takes giii_input_event_t (touch, buttons,
 * keyboard text), so it can be driven by touch only or by a controller only.
 *
 * Safety: the status bar (camera / microphone / USB indicators), the nav bar
 * (Back / HOME), system confirmations and the recovery screen always use the
 * built-in font and palette; a theme that does not load, a broken font or an
 * input profile cannot hide them. Destructive actions need two steps on two
 * different screen positions, at least 600 ms apart.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/gfx/canvas.h"
#include "giii/gfx/font.h"
#include "giii/input/input.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { GIII_LANG_JA = 0, GIII_LANG_EN = 1 } giii_lang_t;

/* --- what the shell shows -------------------------------------------------------------- */

typedef enum {
    GIII_SH_APP = 0,
    GIII_SH_THEME,
    GIII_SH_PROFILE,
    GIII_SH_WIDGET,
    GIII_SH_ASSET,
    GIII_SH_EXTENSION,
} giii_sh_type_t;

typedef enum {
    GIII_TRUST_OFFICIAL = 0, /* official index */
    GIII_TRUST_SIGNED = 1,   /* signed by its author, installed over USB */
    GIII_TRUST_UNSIGNED = 2, /* local build */
    GIII_TRUST_NATIVE = 3,   /* runs outside the VM sandbox */
} giii_sh_trust_t;

typedef struct {
    char id[65];
    char name[65];
    char version[32];
    uint8_t type;         /* giii_sh_type_t */
    uint8_t trust;        /* giii_sh_trust_t */
    bool reviewed;        /* staff ran it on hardware (shown apart from "signed") */
    uint32_t size;        /* bytes on the device / download size */
    uint32_t permissions; /* giii_perm_t bits */
    char features[4][24]; /* required features */
    uint8_t nfeatures;
    bool update_available;
    bool installed;
    bool revoked;
    bool crashed;         /* a native app the OS disabled after it reset the device (#11) */
    bool other_publisher; /* installed from another author (USB); the catalog has its own */
} giii_sh_pkg_t;

typedef struct {
    uint8_t battery; /* percent, 255 = unknown */
    bool charging;
    bool battery_low;
    uint8_t wifi; /* 0 off, 1 searching, 2 connected, 3 no internet */
    bool airplane;
    bool sd_present;
    bool camera_in_use, mic_in_use;
    bool usb_exposed;  /* USB drive or a paired PC */
    bool sd_exported;  /* the entire SD card, including private app data */
    uint8_t usb_link;  /* giii_usb_link_t */
    uint8_t usb_mode;  /* giii_usb_mode_t (#21) */
    uint8_t usb_modes; /* modes this build and board offer (bit = mode); 0 = none to choose */
    bool usb_sending;  /* an app sends input / MIDI to a PC right now (always shown) */
    uint8_t os_update; /* an OS update is being written: percent + 1 (0 = none; always shown) */
    int64_t wall_s;    /* 0 = clock not set */
    uint64_t free_bytes, total_bytes;
} giii_sh_status_t;

typedef struct {
    char app[65];
    uint32_t perms; /* granted */
    bool background;
    bool running;
} giii_sh_app_perms_t;

/* --- themes (#23) ------------------------------------------------------------------------ */

/* CONSOLE: the built-in Home: a row of large app tiles and a dock (Library, Store, ...). */
typedef enum {
    GIII_HOME_LIST = 0,
    GIII_HOME_GRID = 1,
    GIII_HOME_LARGE = 2,
    GIII_HOME_CONSOLE = 3
} giii_home_layout_t;
typedef enum {
    GIII_UI_TAP = 0,
    GIII_UI_BACK = 1,
    GIII_UI_NOTIFY = 2,
    GIII_UI_SOUNDS
} giii_ui_sound_t;

typedef struct {
    const uint16_t *px; /* RGB565, w * h; NULL = none. 0xF81F (magenta) is transparent */
    int16_t w, h;
} giii_shell_image_t;

/* What a theme may change: the content area only. The status bar, the nav bar, system
 * confirmations, the recovery screen and the theme trial controls keep the built-in look. */
typedef struct {
    uint16_t bg, surface, fg, sub, accent, danger, on, button, button_fg, focus;
    uint8_t row_h;  /* 28..56 */
    uint8_t pad;    /* 4..16 */
    uint8_t radius; /* 0..10 */
    uint8_t home;   /* giii_home_layout_t */
    bool separators;
    uint8_t transition;           /* 0 none, 1 slide */
    uint16_t anim_ms;             /* 0..400; reduced motion turns it off */
    const giii_font_t *font;      /* content font (falls back to the built-in); NULL = built-in */
    giii_shell_image_t wallpaper; /* Home background */
    giii_shell_image_t icons[GIII_SH_EXTENSION + 1]; /* by giii_sh_type_t */
} giii_shell_style_t;

void giii_shell_default_style(giii_shell_style_t *out);

#define GIII_THEME_TRY_US (15LL * 1000 * 1000) /* not confirmed by then: back to the old theme */

/* --- settings profiles (#24) ---------------------------------------------------------------- */

typedef enum {
    GIII_SH_PLAN_CHANGE = 0,
    GIII_SH_PLAN_SAME = 1,
    GIII_SH_PLAN_YOURS = 2,   /* the owner's own value stays */
    GIII_SH_PLAN_SKIPPED = 3, /* not on this device / not supported; `to` says why */
} giii_sh_plan_status_t;

typedef struct {
    char label[48];
    char from[48], to[48];
    uint8_t status; /* giii_sh_plan_status_t */
    bool preview;   /* the owner confirms it works (input / screen) */
} giii_sh_plan_row_t;

#define GIII_SH_PLAN_ROWS 24

/* --- extensions (#25) ------------------------------------------------------------------------ */

typedef struct {
    char name[48];
    char point[24]; /* "home.widget", ... */
    char pkg[65];
    bool enabled;
    bool launcher, page; /* can be tried as Home / opened as a settings page */
    char why[64];        /* why it was turned off automatically */
    int8_t home_pos;     /* a widget: its place on Home (-1: not shown) */
} giii_sh_ext_t;

#define GIII_SH_CHOICES 6

/* --- what the shell asks the OS to do --------------------------------------------------- */

typedef struct {
    char path[192]; /* media-relative, OS enumerated; never an app supplied path */
    char name[65];
} giii_sh_file_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool open;
} giii_shell_wifi_ap_t;

typedef struct {
    void *ctx;
    void (*status)(void *ctx, giii_sh_status_t *out);
    /* installed packages, i-th (false past the end) */
    bool (*installed)(void *ctx, uint32_t i, giii_sh_pkg_t *out);
    /* The Home tile image of installed package `id` (its manifest "icon"); false: none, and
     * the tile shows the package colour and first letter. The pixels stay valid until the
     * next call. Optional. */
    bool (*pkg_icon)(void *ctx, const char *id, giii_shell_image_t *out);
    /* What package `id` is, in language `lang` (giii_lang_t) if it says, for its page;
     * installed ones from their manifest "description", others from the catalog. Optional. */
    bool (*pkg_about)(void *ctx, const char *id, uint8_t lang, char *out, size_t cap);
    /* official catalog: 0 ok, GIII_ERR_UNAVAILABLE offline / no index, GIII_ERR_AGAIN loading */
    int (*catalog)(void *ctx, uint32_t i, giii_sh_pkg_t *out);
    int (*get)(void *ctx, const char *id); /* download + install from the catalog */
    /* The same, replacing a copy from another publisher after the owner's two-step consent
     * (that author's saves are set aside, not deleted). Optional. */
    int (*get_replace)(void *ctx, const char *id);
    /* The owner gave Native Trust for this catalog package (#11): remember it. Required to
     * get a native package; without it the shell refuses. */
    int (*native_consent)(void *ctx, const char *id);
    /* The owner re-enables a native app the crash guard disabled; optional. */
    int (*native_enable)(void *ctx, const char *id);
    int (*launch)(void *ctx, const char *id);
    int (*uninstall)(void *ctx, const char *id, bool keep_saves);
    /* A theme (or profile) became the committed choice ("" = built-in default). */
    int (*apply_theme)(void *ctx, const char *id);
    int (*delete_saves)(void *ctx, const char *id);
    bool (*app_perms)(void *ctx, uint32_t i, giii_sh_app_perms_t *out);
    int (*revoke)(void *ctx, const char *app, uint32_t perms);
    int (*stop_app)(void *ctx, const char *app);
    void (*set_volume)(void *ctx, uint8_t percent);
    void (*set_brightness)(void *ctx, uint8_t percent);
    void (*set_airplane)(void *ctx, bool on);
    int (*usb_drive)(void *ctx, bool on); /* MSC export (#20) */
    int (*sd_drive)(void *ctx, bool on);  /* whole-card export: explicit two-step consent */
    bool (*sd_exported)(void *ctx);
    /* Erase the SD card after the owner's two-step consent; optional. */
    int (*sd_format)(void *ctx);
    /* Diagnostics text (crash reports, versions); secrets and media are never included. */
    size_t (*diagnostics)(void *ctx, char *out, size_t cap);
    int (*export_diagnostics)(void *ctx); /* to the PC over USB */
    int (*factory_reset)(void *ctx, bool keep_saves);
    void (*reboot_recovery)(void *ctx);
    /* settings persistence (key/value); optional */
    bool (*load)(void *ctx, const char *key, void *buf, size_t len);
    void (*save)(void *ctx, const char *key, const void *buf, size_t len);
    /* Loads and checks a theme (pure data, nothing runs) and fills *out; the style stays
     * valid until the next call. "" = the built-in style. GIII_ERR_UNAVAILABLE: themes are
     * off for this boot (safe mode): the built-in style is used and the choice is kept. */
    int (*theme_style)(void *ctx, const char *id, giii_shell_style_t *out, char *why,
                       size_t why_len);
    /* UI sounds of the theme (giii_ui_sound_t); not called while muted. Optional. */
    void (*ui_sound)(void *ctx, uint8_t which);
    /* Settings profiles (#24). plan: a dry run of enabling it (nothing changes). enable:
     * *trial = the owner must confirm in time (profile_end_trial), or it reverts. */
    int (*profile_plan)(void *ctx, const char *id, giii_sh_plan_row_t *rows, uint8_t max,
                        uint8_t *n, bool *trial);
    int (*profile_enable)(void *ctx, const char *id, bool *trial);
    int (*profile_end_trial)(void *ctx, bool keep);
    bool (*profile_active)(void *ctx, uint32_t i, char id[65]);
    int (*profile_disable)(void *ctx, const char *id);
    int (*settings_undo)(void *ctx); /* back to before the last profile change */
    /* The owner changed a setting here ("display.brightness", "70"): their own layer. */
    void (*setting_changed)(void *ctx, const char *key, const char *value);
    /* Extensions (#25). widget: the i-th Home widget's current image (false past the end). */
    bool (*widget)(void *ctx, uint8_t i, giii_shell_image_t *out);
    void (*widget_tap)(void *ctx, uint8_t i, int16_t x, int16_t y);
    void (*home_visible)(void *ctx, bool on); /* widgets run only while Home is on screen */
    bool (*ext_item)(void *ctx, uint32_t i, giii_sh_ext_t *out);
    int (*ext_toggle)(void *ctx, uint32_t i);
    /* Moves widget i one place up on Home (home.widgets); optional. */
    int (*widget_up)(void *ctx, uint32_t i);
    int (*ext_open)(void *ctx, uint32_t i);     /* a settings page */
    int (*launcher_try)(void *ctx, uint32_t i); /* a replacement Home, on trial */
    int (*launcher_end)(void *ctx, bool keep);
    bool (*launcher_trial)(void *ctx); /* a replacement Home is on trial */
    /* the owner picked candidate `i` (-1: cancelled) for what an app shared */
    void (*chosen)(void *ctx, int i, bool always);
    /* USB OTG (#21): what the port is (charge, PC sync, controller, MIDI, host). */
    int (*usb_mode)(void *ctx, uint8_t mode);
    /* OS settings only; credentials are never saved in shell preferences. */
    int (*wifi_join)(void *ctx, const char *ssid, const char *password);
    int (*wifi_scan)(void *ctx);
    /* AGAIN while scanning, NOT_FOUND after the final item. Passwords are never returned. */
    int (*wifi_scan_item)(void *ctx, uint16_t i, giii_shell_wifi_ap_t *out);
    void (*text_session)(void *ctx, bool active, bool secret);
    int (*file_item)(void *ctx, uint32_t i, giii_sh_file_t *out);
    int (*file_chosen)(void *ctx, const char *path); /* NULL: cancelled */
    /* Only supplied by the hardware-test firmware profile. Status is observation,
     * not a claim that accuracy, wiring or load tests passed. */
    bool (*hardware_item)(void *ctx, uint32_t i, char name[48], char state[64]);
    int (*hardware_check)(void *ctx, uint32_t i); /* bounded, explicit diagnostic */
} giii_shell_ops_t;

/* --- state ------------------------------------------------------------------------------- */

typedef enum {
    GIII_SCR_FIRST_RUN = 1,
    GIII_SCR_HOME,
    GIII_SCR_LIBRARY,
    GIII_SCR_CATALOG,
    GIII_SCR_DETAIL,
    GIII_SCR_SETTINGS,
    GIII_SCR_DISPLAY,
    GIII_SCR_SOUND,
    GIII_SCR_WIRELESS,
    GIII_SCR_BATTERY,
    GIII_SCR_LANGUAGE,
    GIII_SCR_ACCESS,
    GIII_SCR_PRIVACY,
    GIII_SCR_APP_PERMS,
    GIII_SCR_USB,
    GIII_SCR_STORAGE,
    GIII_SCR_DIAG,
    GIII_SCR_RESET,
    GIII_SCR_RECOVERY,
    GIII_SCR_QUICK,
    GIII_SCR_NOTIFY,
    GIII_SCR_CONFIRM,
    GIII_SCR_KEYBOARD,
    GIII_SCR_ABOUT,
    GIII_SCR_THEME_TRY,    /* a theme on trial: keep it, or it reverts (#23) */
    GIII_SCR_PROFILE_PLAN, /* what enabling a settings profile changes (#24) */
    GIII_SCR_PROFILE_TRY,  /* a profile on trial */
    GIII_SCR_PROFILES,     /* enabled profiles, undo */
    GIII_SCR_EXTENSIONS,   /* widgets, launchers, viewers, settings pages (#25) */
    GIII_SCR_CHOOSER,      /* which app gets what was shared */
    GIII_SCR_LAUNCHER_TRY, /* a replacement Home on trial */
    GIII_SCR_PICKER,
    GIII_SCR_HARDWARE,
    GIII_SCR_COUNT
} giii_screen_t;

typedef struct {
    uint8_t lang;
    uint8_t scale; /* saved 1/2: crisp 12px/16px fonts on the same 320x240 canvas */
    bool high_contrast;
    bool reduced_motion;
    bool left_handed; /* Back / HOME and row actions mirrored */
    bool controller_only;
    bool muted;
    uint8_t volume, brightness;
    bool first_run_done;
    char theme[65]; /* "" = built-in */
    char favorites[6][65];
    char recent[4][65];
    char theme_prev[65];    /* the theme before the last change (undo) */
    char theme_pending[65]; /* on trial; set at boot = the power went before it was kept */
} giii_shell_prefs_t;

#define GIII_SHELL_MAX_ROWS 40
#define GIII_SHELL_STACK 8
#define GIII_SHELL_NOTES 8

typedef struct {
    uint8_t kind;
    uint16_t action;
    uint32_t arg;
    char title[256]; /* every string fits (tests/tools/test_shell_doc.py checks < 240 B) */
    char sub[144];
    char value[24];
    bool on, danger, disabled;
    bool sys;               /* drawn with the built-in look whatever the theme (trial controls) */
    giii_shell_image_t img; /* R_WIDGET: the widget's surface */
} giii_shell_row_t;

typedef struct {
    char text[192];
    uint8_t level; /* 0 info, 1 warning, 2 error */
    int action;    /* recovery action offered with it (0 none) */
} giii_shell_note_t;

typedef struct giii_shell giii_shell_t;

giii_shell_t *giii_shell_create(const giii_shell_ops_t *ops, giii_canvas_t *screen);
void giii_shell_destroy(giii_shell_t *sh);
/* Input from the router (touch, buttons, keyboard text). */
void giii_shell_input(giii_shell_t *sh, const giii_input_event_t *ev);
/* HOME (power key): always reaches Home, from any screen, the keyboard or a dialog. */
void giii_shell_home(giii_shell_t *sh);
/* Open OS-owned media selection; only file_chosen may grant access. */
void giii_shell_pick(giii_shell_t *sh);
/* An app shared something (#25): ask the owner which of `names` gets it; the answer goes to
 * ops.chosen. */
void giii_shell_choose(giii_shell_t *sh, const char *what, const char names[][48], uint8_t n);
/* A replacement Home asked for a built-in screen (GIII_SCR_LIBRARY, _CATALOG, _SETTINGS); Back
 * leads to Home. Other screens are refused (false). */
bool giii_shell_open(giii_shell_t *sh, uint8_t screen);
/* The OS changed settings (a profile was enabled, undone, ...): show and keep these. */
void giii_shell_set_prefs(giii_shell_t *sh, const giii_shell_prefs_t *p);
/* Messages for people (SD removed, broken package, ...). err: giii_err_t; what: context. */
void giii_shell_notify(giii_shell_t *sh, int err, const char *what);
/* A package was installed, updated or removed outside the shell (Wi-Fi store, USB): what is
 * on screen (a package's page, its buttons, the lists) is read again. */
void giii_shell_packages_changed(giii_shell_t *sh);
void giii_shell_tick(giii_shell_t *sh, int64_t now_us);
/* Draws if anything changed; returns true when the screen was redrawn. */
bool giii_shell_render(giii_shell_t *sh);
/* Draws a diagnostic copy with all secret characters masked, preserving the live display. */
bool giii_shell_capture(giii_shell_t *sh, giii_canvas_t *dst);

/* --- for tests and the design document ---------------------------------------------------- */
uint8_t giii_shell_screen(const giii_shell_t *sh);
const giii_shell_prefs_t *giii_shell_prefs(const giii_shell_t *sh);
size_t giii_shell_rows(const giii_shell_t *sh, const giii_shell_row_t **rows);
/* Centre of the row whose title contains `text` (screen coordinates), false if not visible.
 * part: 0 the row, 1 its "-" control, 2 its "+" control (value rows). Scrolls to the row. */
bool giii_shell_find(giii_shell_t *sh, const char *text, int part, int16_t *x, int16_t *y);
/* Where Back (0), HOME (1) and quick settings (2) are on the nav bar. */
void giii_shell_nav_point(const giii_shell_t *sh, int which, int16_t *x, int16_t *y);
const char *giii_shell_screen_name(uint8_t screen);
size_t giii_shell_notes(const giii_shell_t *sh, const giii_shell_note_t **notes);

typedef struct {
    unsigned targets, text_violations;
    int16_t min_width, min_height;
    uint16_t font_height;
} giii_shell_layout_metrics_t;
/* Metrics of the last render and every logical target, including off-screen scroll rows. */
void giii_shell_layout_metrics(giii_shell_t *sh, giii_shell_layout_metrics_t *out);
/* Finds the key labelled `key` on the current layout and focuses it. */
bool giii_shell_keyboard_find(giii_shell_t *sh, const char *key, int16_t *x, int16_t *y);

#ifdef __cplusplus
}
#endif
