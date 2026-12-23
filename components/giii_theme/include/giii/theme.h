/*
 * Themes (#23): declarative data only. A theme package holds theme.json and its assets
 * (fonts, images, sounds), or takes them from an asset package it depends on. Nothing in
 * a theme runs: there is no script, expression or code path in the schema; behaviour
 * belongs in widgets / shell extensions (#25), which are distributed separately.
 *
 * theme.json, schema 1 (every key optional except "schema"; unknown keys are refused):
 *   {"schema": 1,
 *    "colors": {"background", "surface", "text", "subtext", "accent", "danger", "on",
 *               "button", "button_text", "focus"}: "#rrggbb",
 *    "spacing": {"row": 28..56, "padding": 4..16},
 *    "corner": 0..10,
 *    "typography": {"font": "<file>.gft"},
 *    "icons": {"app" | "theme" | "profile" | "widget" | "asset" | "extension": "<file>.bmp"},
 *    "wallpaper": "<file>.bmp",
 *    "sounds": {"tap" | "back" | "notify": "<file>.wav"},
 *    "animation": {"transition": "none" | "slide", "ms": 0..400},
 *    "layout": {"home": "list" | "grid" | "large", "separators": bool}}
 * A file is a path inside the theme package, or "asset:<package id>/<path>" in an asset
 * package the theme lists as a dependency.
 *
 * Checks: text, subtext, button text and the accent must stay readable on what they are
 * drawn on (contrast ratio), so "white on white" is refused, not applied. Assets that do
 * not load (a broken font, a missing or oversized image, a bad sound) fall back to the
 * built-in one with a warning; the theme itself still applies.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/audio/service.h"
#include "giii/err.h"
#include "giii/gfx/font.h"
#include "giii/shell/shell.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_THEME_SCHEMA 1      /* the newest schema this OS reads (older ones too) */
#define GIII_THEME_JSON_MAX 8192 /* theme.json */
#define GIII_THEME_BUDGET ((size_t)400 * 1024) /* decoded assets of one theme in RAM */
#define GIII_THEME_FONT_MAX ((size_t)256 * 1024)
#define GIII_THEME_SOUND_MAX ((size_t)64 * 1024)
#define GIII_THEME_ICON_MAX 48 /* px, square or smaller */
#define GIII_THEME_PATH 96
#define GIII_THEME_WARN 8

typedef enum {
    GIII_TC_BACKGROUND = 0,
    GIII_TC_SURFACE,
    GIII_TC_TEXT,
    GIII_TC_SUBTEXT,
    GIII_TC_ACCENT,
    GIII_TC_DANGER,
    GIII_TC_ON,
    GIII_TC_BUTTON,
    GIII_TC_BUTTON_TEXT,
    GIII_TC_FOCUS,
    GIII_TC_COUNT
} giii_theme_color_t;

typedef struct {
    uint32_t schema;
    uint16_t color[GIII_TC_COUNT];
    uint8_t row, pad, corner, home, transition;
    bool separators;
    uint16_t anim_ms;
    char font[GIII_THEME_PATH];
    char wallpaper[GIII_THEME_PATH];
    char icons[GIII_SH_EXTENSION + 1][GIII_THEME_PATH];
    char sounds[GIII_UI_SOUNDS][GIII_THEME_PATH];
} giii_theme_t;

typedef struct {
    char msg[GIII_THEME_WARN][160];
    uint8_t n;
} giii_theme_warnings_t;

/* Parses and checks theme.json. Refusals name the key and the rule. */
giii_err_t giii_theme_parse(const char *json, size_t len, giii_theme_t *out, char *why,
                            size_t why_len);
/* WCAG contrast ratio of two RGB565 colours, times 100 (100..2100). */
uint32_t giii_contrast_x100(uint16_t a, uint16_t b);

/* Reads a theme's file. "asset:" paths are resolved by the reader. *data is malloc'd. */
typedef struct {
    giii_err_t (*read)(void *ctx, const char *path, size_t max, uint8_t **data, size_t *len);
    void *ctx;
    /* Decoded images; NULL = malloc. Must be releasable with free() (the device passes a
     * PSRAM-preferring allocator so icons stay out of the scarce internal heap). */
    void *(*alloc)(size_t bytes);
} giii_theme_files_t;

typedef struct {
    giii_theme_t t;
    giii_font_t font;
    uint8_t *font_data;
    bool has_font;
    uint16_t *wall;
    int16_t wall_w, wall_h;
    uint16_t *icon[GIII_SH_EXTENSION + 1];
    int16_t icon_w[GIII_SH_EXTENSION + 1], icon_h[GIII_SH_EXTENSION + 1];
    uint8_t *sound_data[GIII_UI_SOUNDS];
    giii_wav_t sound[GIII_UI_SOUNDS];
    size_t bytes; /* decoded assets */
    giii_theme_warnings_t warn;
} giii_theme_loaded_t;

/* Parses theme.json and loads its assets within GIII_THEME_BUDGET. */
giii_err_t giii_theme_load(giii_theme_loaded_t *L, const char *json, size_t len,
                           const giii_theme_files_t *files, char *why, size_t why_len);
void giii_theme_free(giii_theme_loaded_t *L);
/* The shell style of a loaded theme (pointers into L: valid until giii_theme_free). */
void giii_theme_style(const giii_theme_loaded_t *L, giii_shell_style_t *out);

#ifdef __cplusplus
}
#endif
