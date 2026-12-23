#include "giii/shell/shell.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/core/supervisor.h"
#include "strings.h"

/* --- copy -------------------------------------------------------------------------------- */

#define STR_ENUM(id, ja, en) id,
enum { GIII_SHELL_STRINGS(STR_ENUM) S_COUNT };
#define STR_JA(id, ja, en) ja,
#define STR_EN(id, ja, en) en,
/* long literals are split by clang-format; adjacent literals are one string, not a missing comma */
static const char *const k_ja[] = {
    GIII_SHELL_STRINGS(STR_JA)}; // NOLINT(bugprone-suspicious-missing-comma)
static const char *const k_en[] = {
    GIII_SHELL_STRINGS(STR_EN)}; // NOLINT(bugprone-suspicious-missing-comma)

/* --- rows and actions -------------------------------------------------------------------- */

enum {
    R_HEADER = 1,
    R_ITEM,
    R_TOGGLE,
    R_VALUE,
    R_TEXT,
    R_BUTTON,
    R_TABS,
    R_WIDGET,
    R_DOCK, /* console Home: one of the round buttons along the bottom */
    R_HERO, /* details: the package's banner */
};

enum {
    A_NONE = 0,
    A_OPEN,    /* arg = screen */
    A_LAUNCH,  /* arg = recent/favorite slot, title holds the id */
    A_PKG,     /* arg = index in the current list */
    A_FR_LANG, /* arg = lang */
    A_FR_NEXT,
    A_LANG,
    A_TAB, /* tabs row: arg filled by the hit position */
    A_SEARCH,
    A_GET,
    A_RUN,
    A_APPLY,
    A_REVERT,
    A_FAV,
    A_REMOVE_KEEP,
    A_REMOVE_ALL,
    A_DELETE_SAVES,
    A_BRIGHT,
    A_VOLUME,
    A_MUTE,
    A_AIRPLANE,
    A_BIG,
    A_CONTRAST,
    A_MOTION,
    A_LEFT,
    A_CONTROLLER,
    A_USB_DRIVE,
    A_SD_EXPORT,
    A_SD_EXPORT_STOP,
    A_SD_FORMAT,
    A_NATIVE_ENABLE,
    A_APP_PERMS, /* arg = app index */
    A_REVOKE,    /* arg = permission bit */
    A_STOP_APP,  /* title holds the app id */
    A_EXPORT,
    A_RESET_KEEP,
    A_RESET_ALL,
    A_RECOVERY_BOOT,
    A_NOTE, /* arg = note index */
    A_CONFIRM_NEXT,
    A_CONFIRM_DO,
    A_GET_NATIVE,  /* confirm action: Native Trust, then get */
    A_REPLACE,     /* the library's copy instead of another author's: two-step consent */
    A_GET_REPLACE, /* confirm action: replace */
    A_CANCEL,
    A_THEME_KEEP, /* the theme on trial becomes the choice */
    A_THEME_UNDO, /* back to the theme before the trial */
    A_THEMES,     /* the library, themes only */
    A_THEME_PREV, /* try the previous theme again (undo of the last change) */
    A_PLAN,       /* what enabling the profile in detail would change */
    A_PROFILE_ENABLE,
    A_PROFILE_KEEP,
    A_PROFILE_UNDO, /* the trial: back */
    A_PROFILE_OFF,  /* arg = index in the enabled list */
    A_SETTINGS_UNDO,
    A_WIDGET,       /* arg = widget index */
    A_EXT_TOGGLE,   /* arg = extension index (#25) */
    A_WIDGET_UP,    /* arg = extension index */
    A_EXT_OPEN,     /* a settings page */
    A_EXT_TRY,      /* a replacement Home, on trial */
    A_LAUNCHER_OFF, /* back to the built-in Home */
    A_LAUNCHER_KEEP,
    A_LAUNCHER_UNDO,
    A_CHOOSE, /* arg = candidate */
    A_CHOOSE_ALWAYS,
    A_WIFI_JOIN,
    A_WIFI_SCAN,
    A_WIFI_AP,
    A_FILE,
    A_FILE_PAGE,
    A_HW_CHECK,
    A_USB_MODE, /* arg = giii_usb_mode_t (#21) */
};

typedef struct {
    uint8_t screen;
    uint8_t focus;
    int16_t scroll;
    uint32_t arg;
} frame_t;

struct giii_shell {
    /* Keep members grouped by alignment so the private state has no inter-field gaps. */
    giii_canvas_t *screen;
    const giii_font_t *font;
    int64_t confirm_t;
    int64_t now;
    int64_t try_until;      /* a theme on trial reverts at this time */
    int64_t anim_t0;        /* screen transition started */
    const giii_font_t *rf;  /* the font text() draws with */
    int64_t prof_try_until; /* a profile on trial reverts at this time (#24) */
    int64_t widget_drawn;   /* when the widgets were last redrawn */
    int64_t launcher_until; /* a replacement Home on trial goes back to the built-in one then */
    int64_t last_launcher_s;
    int64_t wifi_refreshed;
    int64_t secret_until;
    int64_t kb_cycle_until; /* the kana key typed last steps on until then */
    giii_sh_status_t st;
    giii_shell_style_t style; /* the theme's; the built-in style when none */
    giii_shell_ops_t ops;
    giii_shell_layout_metrics_t metrics;
    giii_shell_row_t rows[GIII_SHELL_MAX_ROWS];
    uint32_t arg;
    int lib_filter; /* -1 all, else type; 99 others */
    uint32_t file_page;
    int wifi_scan_error;
    frame_t stack[GIII_SHELL_STACK];
    giii_sh_app_perms_t perms_app;
    giii_sh_pkg_t detail;
    char detail_about[241]; /* the package's description, fetched when its page opens */
    giii_shell_note_t notes[GIII_SHELL_NOTES];
    giii_sh_pkg_t pkgs[24];
    giii_rect_t text_parent;
    int16_t scroll;
    uint16_t confirm_action;
    int16_t x0, y0, scroll0;
    uint8_t scr;
    uint8_t nrows;
    uint8_t focus;
    uint8_t strip; /* console Home: the app tile shown large (and first) */
    uint8_t depth;
    uint8_t fr_step;
    uint8_t npkgs;
    bool detail_catalog;
    uint8_t confirm_step;
    uint8_t kb_layout;
    uint8_t kb_page;  /* letters: shift; symbols: the second page */
    uint8_t kb_cycle; /* kana key typed last + 1; 0 none */
    uint8_t kb_cycle_index;
    uint8_t kb_purpose; /* 0 search, 1 SSID, 2 secret */
    bool picking;
    uint8_t kb_focus;
    uint8_t nnotes;
    bool down, moved;
    bool hswipe; /* a sideways swipe over the console Home's apps */
    bool dirty;
    bool ctl_used;
    bool themed; /* a theme style is loaded (#23) */
    bool anim;   /* a screen transition is running */
    bool prof_trial;
    uint8_t nplan;
    bool plan_trial;
    uint8_t nchoices;
    uint8_t nwifi;
    bool home_vis;       /* told the OS Home is on screen (widgets run) */
    bool nwidgets;       /* Home shows widgets: redraw them as they change */
    bool launcher_trial; /* a replacement Home is on trial */
    bool choosing;       /* the chooser waits for an answer */
    bool choose_always;
    bool secret_reveal;
    bool capturing;
    bool wifi_show_results;
    char search[32];
    char wifi_ssid[33];
    char kb_text[65];
    char choose_what[96];
    char title[144];
    char confirm_what[144];
    char choices[GIII_SH_CHOICES][48];
    giii_shell_prefs_t prefs;
    giii_sh_plan_row_t plan[GIII_SH_PLAN_ROWS];
    char picker_paths[GIII_SHELL_MAX_ROWS - 2][192];
    giii_shell_wifi_ap_t wifi_aps[32];
};

static const char *tr(const giii_shell_t *sh, int id)
{
    return sh->prefs.lang == GIII_LANG_EN ? k_en[id] : k_ja[id];
}

/* --- palette ----------------------------------------------------------------------------- */

typedef struct {
    uint16_t bg, fg, sub, accent, danger, bar, bar_fg, on, surface, button, button_fg, focus;
} pal_t;

/* The built-in look (#22 redesign): a near-black ground, warm off-white text and one signal
 * orange, as on a game console. Buttons put dark text on the orange. */
#define C_BG giii_rgb(14, 15, 18)
#define C_SURFACE giii_rgb(26, 28, 33)
#define C_RAISED giii_rgb(38, 40, 47)
#define C_FG giii_rgb(242, 240, 235)
#define C_SUB giii_rgb(170, 167, 160)
#define C_ACCENT giii_rgb(255, 106, 26)
#define C_DANGER giii_rgb(235, 72, 60)

static pal_t system_palette(const giii_shell_t *sh)
{
    if (sh->prefs.high_contrast) {
        return (pal_t){0x0000, 0xFFFF, 0xFFFF, 0xFFE0, 0xF800, 0x0000,
                       0xFFFF, 0xFFE0, 0x0000, 0xFFE0, 0x0000, 0xFFE0};
    }
    return (pal_t){C_BG, C_FG,     C_SUB,     C_ACCENT, C_DANGER, C_BG,
                   C_FG, C_ACCENT, C_SURFACE, C_ACCENT, C_BG,     C_ACCENT};
}

void giii_shell_default_style(giii_shell_style_t *out)
{
    memset(out, 0, sizeof(*out));
    out->bg = C_BG;
    out->surface = C_SURFACE;
    out->fg = C_FG;
    out->sub = C_SUB;
    out->accent = C_ACCENT;
    out->danger = C_DANGER;
    out->on = C_ACCENT;
    out->button = C_ACCENT;
    out->button_fg = C_BG;
    out->focus = C_ACCENT;
    out->row_h = 44;
    out->pad = 12;
    out->radius = 10;
    out->home = GIII_HOME_CONSOLE;
}

/* The owner's readability choices win over any theme. */
static bool themed(const giii_shell_t *sh)
{
    return sh->themed && !sh->prefs.high_contrast;
}

/* The theme may colour the content area; the bars and dialogs never use it. */
static pal_t content_palette(const giii_shell_t *sh)
{
    pal_t p = system_palette(sh);
    if (themed(sh)) {
        const giii_shell_style_t *t = &sh->style;
        p.bg = t->bg;
        p.fg = t->fg;
        p.sub = t->sub;
        p.accent = t->accent;
        p.danger = t->danger;
        p.on = t->on;
        p.surface = t->surface;
        p.button = t->button;
        p.button_fg = t->button_fg;
        p.focus = t->focus;
    }
    return p;
}

static bool system_screen(const giii_shell_t *sh)
{
    /* the chooser and the Home trial are the OS asking: an app's theme cannot dress them up */
    return sh->scr == GIII_SCR_CONFIRM || sh->scr == GIII_SCR_RECOVERY ||
           sh->scr == GIII_SCR_FIRST_RUN || sh->scr == GIII_SCR_CHOOSER ||
           sh->scr == GIII_SCR_LAUNCHER_TRY || sh->scr == GIII_SCR_PICKER ||
           sh->scr == GIII_SCR_HARDWARE || (sh->scr == GIII_SCR_KEYBOARD && sh->kb_purpose != 0);
}

/* The font a row is drawn with: the theme's in the content area, never in system parts. */
static const giii_font_t *system_font(const giii_shell_t *sh)
{
    return sh->prefs.scale == 2 ? giii_font_builtin_large() : sh->font;
}

static const giii_font_t *row_font(const giii_shell_t *sh, const giii_shell_row_t *r)
{
    if (sh->prefs.scale == 2) {
        return system_font(sh);
    }
    if (system_screen(sh) || (r != NULL && r->sys) || !themed(sh) || sh->style.font == NULL) {
        return sh->font;
    }
    return sh->style.font;
}

static uint8_t home_layout(const giii_shell_t *sh)
{
    if (sh->scr != GIII_SCR_HOME)
        return GIII_HOME_LIST;
    return themed(sh) ? sh->style.home : GIII_HOME_CONSOLE;
}

/* --- layout (320x240 in both font sizes; saved scale=2 selects the crisp 16px font) ---- */

#define STATUS_H 20
#define TITLE_H 44 /* the top bar: Back, the title, HOME (built-in look, never themed) */
#define NAV_BTN 40 /* Back / HOME targets in the top bar */
#define ROW_H 44
#define HEADER_H 18
#define TILE_H 66
#define CARD_X 6      /* list rows are cards inset from the screen edge */
#define STRIP_BIG 112 /* console Home: the current app's tile */
#define STRIP_SMALL 92
#define STRIP_GAP 12
#define DOCK_H 60
#define GRID_H 100 /* Library / Store tiles */

static int16_t lw(const giii_shell_t *sh)
{
    return sh->screen->w;
}

static int16_t lh(const giii_shell_t *sh)
{
    return sh->screen->h;
}

/* The console Home has no top bar: its dock leads everywhere and HOME is where it already is. */
static bool bare_home(const giii_shell_t *sh)
{
    return sh->scr == GIII_SCR_HOME && home_layout(sh) == GIII_HOME_CONSOLE;
}

static int16_t content_top(const giii_shell_t *sh)
{
    return (int16_t)(bare_home(sh) ? STATUS_H : STATUS_H + TITLE_H);
}

static int16_t content_bottom(const giii_shell_t *sh)
{
    return lh(sh);
}

static int text_lines(const giii_font_t *f, const char *s, int width)
{
    /* the font's own line breaking, so the layout matches what giii_draw_text draws */
    int h = giii_text_height(f, width, 2, s, strlen(s));
    int n = h / (f->height + 2);
    return n > 0 ? n : 1;
}

static int16_t pad(const giii_shell_t *sh, const giii_shell_row_t *r)
{
    return (int16_t)(themed(sh) && !system_screen(sh) && !r->sys ? sh->style.pad : 12);
}

static bool large_item(const giii_shell_t *sh, const giii_shell_row_t *r)
{
    return home_layout(sh) == GIII_HOME_LARGE && r->kind == R_ITEM &&
           (r->action == A_LAUNCH || r->action == A_OPEN);
}

/* A short value ("1.0.0", "2", "…") sits at the right of a one-line title. */
static bool value_beside(const giii_shell_t *sh, const giii_shell_row_t *r)
{
    if (r->kind != R_ITEM || !r->value[0] || large_item(sh, r))
        return false;
    const giii_font_t *f = row_font(sh, r);
    int tw = lw(sh) - 2 * (themed(sh) && !system_screen(sh) && !r->sys ? sh->style.pad : 12);
    int need = giii_text_width(f, r->title, strlen(r->title)) +
               giii_text_width(f, r->value, strlen(r->value)) + 16;
    return need <= tw;
}

static int16_t row_height(const giii_shell_t *sh, const giii_shell_row_t *r)
{
    const giii_font_t *f = row_font(sh, r);
    int16_t base = ROW_H;
    if (themed(sh) && !system_screen(sh) && !r->sys) {
        base = (int16_t)(sh->style.row_h > ROW_H ? sh->style.row_h : ROW_H);
    }
    int16_t tw = (int16_t)(lw(sh) - 2 * pad(sh, r));
    switch (r->kind) {
    case R_HEADER:
        return (int16_t)(f->height + 6 > HEADER_H ? f->height + 6 : HEADER_H);
    case R_HERO:
        return (int16_t)(2 * (f->height + 2) + 64);
    case R_TEXT:
        return (int16_t)(text_lines(f, r->title, tw) * (f->height + 2) + 8);
    case R_ITEM: {
        if (r->action == A_WIFI_AP && r->arg < sh->nwifi && !sh->wifi_aps[r->arg].open)
            tw = (int16_t)(tw - 20);
        if (large_item(sh, r)) {
            tw = (int16_t)(tw - 48);
        }
        /* long titles (notifications, messages) wrap instead of running off the screen */
        int n = text_lines(f, r->title, tw);
        int b = n * (f->height + 2) + 8;
        if (r->sub[0])
            b += f->height + 2;
        if (r->value[0] && !value_beside(sh, r))
            b += f->height + 2;
        return (int16_t)(b > base ? b : base);
    }
    case R_TOGGLE: {
        int h = text_lines(f, r->title, tw - 64) * (f->height + 2) + 8;
        return (int16_t)(h > base ? h : base);
    }
    case R_VALUE:
        return (int16_t)(text_lines(f, r->title, tw) * (f->height + 2) + ROW_H + 8);
    case R_BUTTON: {
        int h = text_lines(f, r->title, tw - 8) * (f->height + 2) + 12;
        return (int16_t)(h > base ? h : base);
    }
    default:
        return base;
    }
}

typedef struct {
    int16_t x, y, w, h; /* y from the top of the content, before scrolling */
} lay_t;

static bool is_tile(const giii_shell_t *sh, const giii_shell_row_t *r)
{
    return home_layout(sh) == GIII_HOME_GRID && r->kind == R_ITEM && r->action == A_LAUNCH;
}

/* Console Home: the recent and favourite apps, side by side. */
static bool is_strip(const giii_shell_t *sh, const giii_shell_row_t *r)
{
    return home_layout(sh) == GIII_HOME_CONSOLE && r->kind == R_ITEM && r->action == A_LAUNCH;
}

/* Library and Store: packages as a grid of tiles. */
static bool is_grid(const giii_shell_t *sh, const giii_shell_row_t *r)
{
    return (sh->scr == GIII_SCR_LIBRARY || sh->scr == GIII_SCR_CATALOG) && r->kind == R_ITEM &&
           r->action == A_PKG;
}

/* Quick settings: switches as large tiles, two to a line. */
static bool is_qtile(const giii_shell_t *sh, const giii_shell_row_t *r)
{
    return sh->scr == GIII_SCR_QUICK && r->kind == R_TOGGLE;
}

static int grid_cols(const giii_shell_t *sh)
{
    return sh->prefs.scale == 2 ? 2 : 3;
}

static int16_t strip_caption_h(const giii_shell_t *sh)
{
    return (int16_t)(row_font(sh, NULL)->height + 12);
}

/* Where every row goes; returns the total height. Tiles flow in lines; the console Home's apps
 * are one line (the current one large and first) and its dock sits at the bottom. */
static int16_t layout(const giii_shell_t *sh, lay_t *out)
{
    int16_t w = lw(sh), y = 0;
    int cols = w >= 240 ? 3 : 2, col = 0;
    int16_t tw = (int16_t)(w / cols);
    int16_t wx = 0, wline = 0;
    int gcols = grid_cols(sh), gcol = 0, qcol = 0;
    int16_t gw = (int16_t)((w - 2 * CARD_X) / gcols);
    int16_t qw = (int16_t)((w - 2 * CARD_X) / 2);
    int strip_n = 0, ndock = 0;
    bool strip_open = false;
    for (uint8_t i = 0; i < sh->nrows; i++) {
        if (is_strip(sh, &sh->rows[i]))
            strip_n++;
        if (sh->rows[i].kind == R_DOCK)
            ndock++;
    }
    int cur = sh->strip < strip_n ? sh->strip : 0, k = 0, d = 0;
    for (uint8_t i = 0; i < sh->nrows; i++) {
        const giii_shell_row_t *r = &sh->rows[i];
        if (r->kind == R_DOCK) {
            continue; /* placed last */
        }
        /* close an open line of tiles before anything else */
        bool grid = is_grid(sh, r), qt = is_qtile(sh, r), strip = is_strip(sh, r);
        if (!grid && gcol != 0) {
            gcol = 0;
            y = (int16_t)(y + GRID_H);
        }
        if (!qt && qcol != 0) {
            qcol = 0;
            y = (int16_t)(y + ROW_H + 24);
        }
        if (!strip && strip_open) {
            strip_open = false;
            y = (int16_t)(y + STRIP_BIG + 6 + strip_caption_h(sh));
        }
        if (r->kind == R_WIDGET) {
            /* widgets flow side by side at their own size; a line as high as its tallest */
            int16_t ww = (int16_t)(r->img.w + 8), wh = (int16_t)(r->img.h + 8);
            if (ww < ROW_H)
                ww = ROW_H;
            if (wh < ROW_H)
                wh = ROW_H;
            if (col != 0) {
                col = 0;
                y = (int16_t)(y + TILE_H);
            }
            if (wx > 0 && wx + ww > w) {
                y = (int16_t)(y + wline);
                wx = 0;
                wline = 0;
            }
            out[i] = (lay_t){wx, y, ww, wh};
            wx = (int16_t)(wx + ww);
            wline = (int16_t)(wh > wline ? wh : wline);
            continue;
        }
        if (wx > 0) {
            y = (int16_t)(y + wline);
            wx = 0;
            wline = 0;
        }
        if (strip) {
            if (!strip_open) {
                strip_open = true;
                y = (int16_t)(y + 6);
            }
            int16_t size = k == cur ? STRIP_BIG : STRIP_SMALL;
            int16_t x = (int16_t)(12 + (k - cur) * (STRIP_SMALL + STRIP_GAP) +
                                  (k > cur ? STRIP_BIG - STRIP_SMALL : 0));
            out[i] = (lay_t){x, (int16_t)(y + STRIP_BIG - size), size, size};
            k++;
            continue;
        }
        if (grid) {
            out[i] = (lay_t){(int16_t)(CARD_X + gcol * gw), y, gw, GRID_H};
            if (++gcol == gcols) {
                gcol = 0;
                y = (int16_t)(y + GRID_H);
            }
            continue;
        }
        if (qt) {
            out[i] = (lay_t){(int16_t)(CARD_X + qcol * qw), y, qw, (int16_t)(ROW_H + 20)};
            if (++qcol == 2) {
                qcol = 0;
                y = (int16_t)(y + ROW_H + 24);
            }
            continue;
        }
        if (is_tile(sh, r)) {
            out[i] = (lay_t){(int16_t)(col * tw), y, tw, TILE_H};
            if (++col == cols) {
                col = 0;
                y = (int16_t)(y + TILE_H);
            }
            continue;
        }
        if (col != 0) {
            col = 0;
            y = (int16_t)(y + TILE_H);
        }
        int16_t h = row_height(sh, r);
        out[i] = (lay_t){0, y, w, h};
        y = (int16_t)(y + h + 4);
    }
    if (gcol != 0)
        y = (int16_t)(y + GRID_H);
    if (qcol != 0)
        y = (int16_t)(y + ROW_H + 24);
    if (strip_open)
        y = (int16_t)(y + STRIP_BIG + 6 + strip_caption_h(sh));
    if (col != 0)
        y = (int16_t)(y + TILE_H);
    if (wx > 0)
        y = (int16_t)(y + wline);
    if (ndock > 0) {
        /* at the bottom of the screen, or after the content when that is taller */
        int16_t view = (int16_t)(content_bottom(sh) - content_top(sh));
        int16_t dy = (int16_t)(y > view - DOCK_H ? y : view - DOCK_H);
        for (uint8_t i = 0; i < sh->nrows; i++) {
            if (sh->rows[i].kind == R_DOCK) {
                out[i] = (lay_t){(int16_t)(d * w / ndock), dy,
                                 (int16_t)((d + 1) * w / ndock - d * w / ndock), DOCK_H};
                d++;
            }
        }
        y = (int16_t)(dy + DOCK_H);
    }
    return y;
}

/* The index among the console Home's app tiles of row i (-1: not one). */
static int strip_index(const giii_shell_t *sh, int i)
{
    if (i < 0 || i >= sh->nrows || !is_strip(sh, &sh->rows[i]))
        return -1;
    int k = 0;
    for (int j = 0; j < i; j++)
        if (is_strip(sh, &sh->rows[j]))
            k++;
    return k;
}

/* --- building views ------------------------------------------------------------------------ */

/* A cut that lands inside a UTF-8 sequence drops the partial character. */
static void utf8_trim(char *s, size_t cap)
{
    size_t n = strlen(s);
    if (n + 1 < cap) {
        return;
    }
    size_t i = n;
    while (i > 0 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) {
        i--;
    }
    if (i > 0 && ((unsigned char)s[i - 1] & 0x80) != 0) {
        unsigned char lead = (unsigned char)s[i - 1];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
        if (n - (i - 1) < need) {
            s[i - 1] = '\0';
        }
    }
}

static giii_shell_row_t *add(giii_shell_t *sh, uint8_t kind, uint16_t action, uint32_t arg,
                             const char *title)
{
    if (sh->nrows >= GIII_SHELL_MAX_ROWS) {
        return &sh->rows[GIII_SHELL_MAX_ROWS - 1];
    }
    giii_shell_row_t *r = &sh->rows[sh->nrows++];
    memset(r, 0, sizeof(*r));
    r->kind = kind;
    r->action = action;
    r->arg = arg;
    (void)snprintf(r->title, sizeof(r->title), "%.255s", title != NULL ? title : "");
    utf8_trim(r->title, sizeof(r->title));
    return r;
}

static void sub(giii_shell_row_t *r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void sub(giii_shell_row_t *r, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(r->sub, sizeof(r->sub), fmt, ap);
    utf8_trim(r->sub, sizeof(r->sub));
    va_end(ap);
}

static void val(giii_shell_row_t *r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void val(giii_shell_row_t *r, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(r->value, sizeof(r->value), fmt, ap);
    utf8_trim(r->value, sizeof(r->value));
    va_end(ap);
}

static const char *type_name(const giii_shell_t *sh, uint8_t t)
{
    static const char *ja[] = {"アプリ",       "テーマ",   "設定プロファイル",
                               "ウィジェット", "アセット", "拡張"};
    static const char *en[] = {"App", "Theme", "Profile", "Widget", "Asset", "Extension"};
    return t <= GIII_SH_EXTENSION ? (sh->prefs.lang == GIII_LANG_EN ? en[t] : ja[t]) : "?";
}

static const char *trust_name(const giii_shell_t *sh, uint8_t t)
{
    static const int ids[] = {S_OFFICIAL, S_SIGNED, S_UNSIGNED, S_NATIVE};
    return t <= GIII_TRUST_NATIVE ? tr(sh, ids[t]) : "?";
}

static void perm_names(const giii_shell_t *sh, uint32_t perms, char *out, size_t cap)
{
    static const struct {
        uint32_t bit;
        const char *ja, *en;
    } k[] = {{GIII_PERM_NETWORK, "ネットワーク", "network"},
             {GIII_PERM_BLUETOOTH, "Bluetooth", "Bluetooth"},
             {GIII_PERM_CAMERA, "カメラ", "camera"},
             {GIII_PERM_MICROPHONE, "マイク", "microphone"},
             {GIII_PERM_EXTERNAL_BUS, "拡張ポート", "expansion port"},
             {GIII_PERM_SHARED_FILES, "共有ファイル", "shared files"},
             {GIII_PERM_BACKGROUND, "バックグラウンド", "background"}};
    out[0] = '\0';
    size_t n = 0;
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        if (perms & k[i].bit) {
            int w = snprintf(out + n, cap - n, "%s%s", n ? ", " : "",
                             sh->prefs.lang == GIII_LANG_EN ? k[i].en : k[i].ja);
            n = w > 0 && (size_t)w < cap - n ? n + (size_t)w : n;
        }
    }
    if (n == 0) {
        (void)snprintf(out, cap, "%s", tr(sh, S_NONE));
    }
}

static bool is_favorite(const giii_shell_t *sh, const char *id)
{
    for (int i = 0; i < 6; i++) {
        if (strcmp(sh->prefs.favorites[i], id) == 0) {
            return true;
        }
    }
    return false;
}

static void build_wifi(giii_shell_t *sh)
{
    sh->nwifi = 0;
    if (sh->ops.wifi_scan != NULL)
        add(sh, R_BUTTON, A_WIFI_SCAN, 0, tr(sh, S_WIFI_SCAN));
    if (sh->ops.wifi_join != NULL)
        add(sh, R_BUTTON, A_WIFI_JOIN, 0,
            tr(sh, sh->ops.wifi_scan != NULL ? S_WIFI_HIDDEN : S_WIFI_JOIN));
    if (sh->wifi_scan_error != GIII_OK)
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_N_NETWORK));
    if (sh->ops.wifi_scan_item == NULL)
        return;
    for (uint16_t i = 0; i < 32; i++) {
        giii_shell_wifi_ap_t ap;
        int err = sh->ops.wifi_scan_item(sh->ops.ctx, i, &ap);
        if (err != GIII_OK) {
            if (i == 0 && err != GIII_ERR_AGAIN)
                sh->wifi_show_results = false;
            if (i == 0)
                add(sh, R_TEXT, A_NONE, 0,
                    tr(sh, err == GIII_ERR_AGAIN       ? S_LOADING
                           : err == GIII_ERR_NOT_FOUND ? S_NONE
                                                       : S_N_NETWORK));
            break;
        }
        ap.ssid[32] = '\0';
        if (!ap.ssid[0])
            continue; /* hidden SSIDs use manual entry */
        sh->wifi_aps[sh->nwifi] = ap;
        giii_shell_row_t *r = add(sh, R_ITEM, A_WIFI_AP, sh->nwifi++, ap.ssid);
        sub(r, "%d dBm · %s", ap.rssi, tr(sh, ap.open ? S_WIFI_OPEN : S_WIFI_LOCKED));
        r->disabled = sh->ops.wifi_join == NULL;
    }
}

static void build_first_run(giii_shell_t *sh)
{
    switch (sh->fr_step) {
    case 0:
        (void)snprintf(sh->title, sizeof(sh->title), "%s / Welcome", tr(sh, S_WELCOME));
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_FR_LANG));
        add(sh, R_ITEM, A_FR_LANG, GIII_LANG_JA, "日本語");
        add(sh, R_ITEM, A_FR_LANG, GIII_LANG_EN, "English");
        break;
    case 1:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_FR_TIME));
        add(sh, R_TEXT, A_NONE, 0, tr(sh, sh->st.wall_s != 0 ? S_FR_TIME_SET : S_FR_TIME_UNSET));
        add(sh, R_BUTTON, A_FR_NEXT, 0, tr(sh, S_NEXT));
        break;
    case 2:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_FR_INPUT));
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_FR_INPUT_TEXT));
        add(sh, R_BUTTON, A_FR_NEXT, 0, tr(sh, S_NEXT));
        break;
    case 3:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_WIFI));
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_FR_WIFI_TEXT));
        add(sh, R_BUTTON, A_FR_NEXT, 0, tr(sh, S_LATER));
        build_wifi(sh);
        break;
    case 4:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_SD));
        add(sh, R_TEXT, A_NONE, 0, tr(sh, sh->st.sd_present ? S_FR_SD_YES : S_FR_SD_NO));
        add(sh, R_BUTTON, A_FR_NEXT, 0, tr(sh, S_NEXT));
        break;
    default:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_FR_DONE));
        add(sh, R_BUTTON, A_FR_NEXT, 0, tr(sh, S_START));
        break;
    }
}

static void find_pkg_name(giii_shell_t *sh, const char *id, char *out, size_t cap)
{
    giii_sh_pkg_t p;
    for (uint32_t i = 0; sh->ops.installed != NULL && sh->ops.installed(sh->ops.ctx, i, &p); i++) {
        if (strcmp(p.id, id) == 0) {
            (void)snprintf(out, cap, "%s", p.name);
            return;
        }
    }
    (void)snprintf(out, cap, "%s", id);
}

static void home_widgets(giii_shell_t *sh)
{
    giii_shell_image_t img;
    for (uint8_t i = 0; sh->ops.widget != NULL && i < 4 && sh->ops.widget(sh->ops.ctx, i, &img);
         i++) {
        if (img.px == NULL || img.w <= 0 || img.h <= 0) {
            continue;
        }
        if (!sh->nwidgets) {
            add(sh, R_HEADER, A_NONE, 0, tr(sh, S_WIDGETS));
            sh->nwidgets = true;
        }
        char t[64];
        (void)snprintf(t, sizeof(t), "%s %u", tr(sh, S_WIDGET), (unsigned)(i + 1));
        add(sh, R_WIDGET, A_WIDGET, i, t)->img = img;
    }
}

static void build_home(giii_shell_t *sh)
{
    (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_HOME));
    if (sh->nnotes > 0 && home_layout(sh) != GIII_HOME_CONSOLE) {
        giii_shell_row_t *r = add(sh, R_ITEM, A_OPEN, GIII_SCR_NOTIFY, tr(sh, S_NOTIFY));
        val(r, "%u", sh->nnotes);
    }
    bool console = home_layout(sh) == GIII_HOME_CONSOLE;
    sh->nwidgets = false;
    if (!console)
        home_widgets(sh);
    bool any = false;
    for (int i = 0; i < 4; i++) {
        if (sh->prefs.recent[i][0]) {
            if (!any && !console) {
                add(sh, R_HEADER, A_NONE, 0, tr(sh, S_RECENT));
                any = true;
            }
            char name[72];
            find_pkg_name(sh, sh->prefs.recent[i], name, sizeof(name));
            giii_shell_row_t *r = add(sh, R_ITEM, A_LAUNCH, (uint32_t)i, name);
            (void)snprintf(r->sub, sizeof(r->sub), "%s", sh->prefs.recent[i]);
        }
    }
    any = false;
    for (int i = 0; i < 6; i++) {
        bool dup = false; /* the console Home shows each app once */
        for (int j = 0; console && j < 4; j++)
            dup = dup || strcmp(sh->prefs.recent[j], sh->prefs.favorites[i]) == 0;
        if (sh->prefs.favorites[i][0] && !dup) {
            if (!any && !console) {
                add(sh, R_HEADER, A_NONE, 0, tr(sh, S_FAVORITES));
                any = true;
            }
            char name[72];
            find_pkg_name(sh, sh->prefs.favorites[i], name, sizeof(name));
            giii_shell_row_t *r = add(sh, R_ITEM, A_LAUNCH, (uint32_t)(10 + i), name);
            (void)snprintf(r->sub, sizeof(r->sub), "%s", sh->prefs.favorites[i]);
        }
    }
    if (console) {
        /* the apps go first, as one line of tiles, then the widgets; the dock leads to the rest */
        uint8_t nstrip = 0;
        for (uint8_t i = 0; i < sh->nrows; i++)
            if (is_strip(sh, &sh->rows[i]))
                nstrip++;
        if (nstrip == 0) {
            add(sh, R_TEXT, A_NONE, 0, tr(sh, S_HOME_EMPTY));
        } else if (sh->strip >= nstrip) {
            sh->strip = 0;
        }
        home_widgets(sh);
        add(sh, R_DOCK, A_OPEN, GIII_SCR_LIBRARY, tr(sh, S_LIBRARY));
        add(sh, R_DOCK, A_OPEN, GIII_SCR_CATALOG, tr(sh, S_CATALOG));
        giii_shell_row_t *n = add(sh, R_DOCK, A_OPEN, GIII_SCR_NOTIFY, tr(sh, S_NOTIFY_SHORT));
        if (sh->nnotes > 0)
            val(n, "%u", sh->nnotes);
        add(sh, R_DOCK, A_OPEN, GIII_SCR_QUICK, tr(sh, S_QUICK));
        add(sh, R_DOCK, A_OPEN, GIII_SCR_SETTINGS, tr(sh, S_SETTINGS));
        return;
    }
    add(sh, R_HEADER, A_NONE, 0, tr(sh, S_MENU));
    add(sh, R_ITEM, A_OPEN, GIII_SCR_LIBRARY, tr(sh, S_LIBRARY));
    add(sh, R_ITEM, A_OPEN, GIII_SCR_CATALOG, tr(sh, S_CATALOG));
    add(sh, R_ITEM, A_OPEN, GIII_SCR_SETTINGS, tr(sh, S_SETTINGS));
}

static bool filter_ok(const giii_shell_t *sh, const giii_sh_pkg_t *p)
{
    if (sh->search[0] && strstr(p->name, sh->search) == NULL && strstr(p->id, sh->search) == NULL) {
        return false;
    }
    if (sh->lib_filter < 0) {
        return true;
    }
    if (sh->lib_filter == 99) {
        return p->type != GIII_SH_APP && p->type != GIII_SH_THEME;
    }
    return p->type == sh->lib_filter;
}

static void tabs_row(giii_shell_t *sh)
{
    giii_shell_row_t *r = add(sh, R_TABS, A_TAB, 0, "");
    (void)snprintf(r->sub, sizeof(r->sub), "%s|%s|%s|%s", tr(sh, S_ALL), tr(sh, S_APPS),
                   tr(sh, S_THEMES), tr(sh, S_OTHERS));
    r->arg = sh->lib_filter < 0                ? 0
             : sh->lib_filter == GIII_SH_APP   ? 1
             : sh->lib_filter == GIII_SH_THEME ? 2
                                               : 3;
}

static void pkg_row(giii_shell_t *sh, const giii_sh_pkg_t *p)
{
    if (sh->npkgs >= sizeof(sh->pkgs) / sizeof(sh->pkgs[0])) {
        return;
    }
    sh->pkgs[sh->npkgs] = *p;
    giii_shell_row_t *r = add(sh, R_ITEM, A_PKG, sh->npkgs++, p->name);
    sub(r, "%s · %s", type_name(sh, p->type), p->version);
    if (p->update_available) {
        val(r, "%s", tr(sh, S_UPDATE));
    }
}

static void build_library(giii_shell_t *sh)
{
    (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_LIBRARY));
    tabs_row(sh);
    giii_shell_row_t *s = add(sh, R_ITEM, A_SEARCH, 0, tr(sh, S_SEARCH));
    val(s, "%s", sh->search[0] ? sh->search : "…");
    sh->npkgs = 0;
    giii_sh_pkg_t p;
    for (uint32_t i = 0; sh->ops.installed != NULL && sh->ops.installed(sh->ops.ctx, i, &p); i++) {
        if (filter_ok(sh, &p)) {
            pkg_row(sh, &p);
        }
    }
    if (sh->npkgs == 0) {
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_NOTHING_YET));
    }
}

static void build_catalog(giii_shell_t *sh)
{
    (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_CATALOG));
    tabs_row(sh);
    sh->npkgs = 0;
    giii_sh_pkg_t p;
    int err = 0;
    for (uint32_t i = 0; sh->ops.catalog != NULL; i++) {
        err = sh->ops.catalog(sh->ops.ctx, i, &p);
        if (err != 0) {
            break;
        }
        if (filter_ok(sh, &p)) {
            pkg_row(sh, &p);
        }
    }
    if (sh->npkgs == 0 && err == GIII_ERR_AGAIN) {
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_LOADING));
    } else if (sh->npkgs == 0 && (err == GIII_ERR_UNAVAILABLE || sh->ops.catalog == NULL)) {
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_OFFLINE));
        add(sh, R_BUTTON, A_OPEN, GIII_SCR_WIRELESS, tr(sh, S_WIFI_SETTINGS));
    } else if (sh->npkgs == 0) {
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_NOTHING_YET));
    }
}

static void build_detail(giii_shell_t *sh)
{
    giii_sh_pkg_t *p = &sh->detail;
    (void)snprintf(sh->title, sizeof(sh->title), "%s", p->name);
    if (p->revoked) {
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_REVOKED));
    }
    if (p->crashed && p->installed) {
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_CRASHED));
        if (sh->ops.native_enable != NULL)
            add(sh, R_ITEM, A_NATIVE_ENABLE, 0, tr(sh, S_NATIVE_ENABLE))->danger = true;
    }
    giii_shell_row_t *r = add(sh, R_HERO, A_NONE, 0, p->name);
    sub(r, "%s · %.20s", type_name(sh, p->type), p->version);
    bool runnable = p->installed && p->type == GIII_SH_APP && !p->crashed;
    if (runnable) /* the main thing to do, right under the banner */
        add(sh, R_BUTTON, A_RUN, 0, tr(sh, S_LAUNCH));
    if (sh->detail_about[0])
        add(sh, R_TEXT, A_NONE, 0, sh->detail_about);
    r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_TYPE));
    val(r, "%s", type_name(sh, p->type));
    r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_VERSION));
    val(r, "%.20s", p->version);
    r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_ORIGIN));
    sub(r, "%s", trust_name(sh, p->trust));
    r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_REVIEWED));
    val(r, "%s", tr(sh, p->reviewed ? S_DONE : S_NOT_YET));
    r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_SIZE));
    val(r, "%u KB", (unsigned)((p->size + 1023) / 1024));
    r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_PERMS));
    perm_names(sh, p->permissions, r->sub, sizeof(r->sub));
    if (p->nfeatures > 0) {
        r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_FEATURES));
        for (uint8_t i = 0; i < p->nfeatures; i++) {
            size_t n = strlen(r->sub);
            (void)snprintf(r->sub + n, sizeof(r->sub) - n, "%s%.20s", i ? ", " : "",
                           p->features[i]);
        }
    }
    if (!p->installed) {
        if (!p->revoked) {
            add(sh, R_BUTTON, A_GET, 0, tr(sh, S_GET));
        }
        return;
    }
    if (p->update_available && sh->ops.get != NULL) {
        add(sh, R_BUTTON, A_GET, 0, tr(sh, S_UPDATE));
    } else if (p->other_publisher && sh->ops.get_replace != NULL) {
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_OTHER_PUBLISHER));
        add(sh, R_BUTTON, A_REPLACE, 0, tr(sh, S_REPLACE));
    }
    if (runnable || p->type == GIII_SH_APP) {
        add(sh, R_ITEM, A_FAV, 0, tr(sh, is_favorite(sh, p->id) ? S_FAV_DEL : S_FAV_ADD));
    } else if (p->type == GIII_SH_THEME) {
        bool current = strcmp(sh->prefs.theme, p->id) == 0;
        add(sh, R_BUTTON, current ? A_REVERT : A_APPLY, 0, tr(sh, current ? S_REVERT : S_APPLY));
        if (!current && strcmp(sh->prefs.theme_prev, sh->prefs.theme) != 0) {
            add(sh, R_ITEM, A_THEME_PREV, 0, tr(sh, S_THEME_PREV));
        }
    } else if (p->type == GIII_SH_PROFILE) {
        add(sh, R_BUTTON, sh->ops.profile_plan != NULL ? A_PLAN : A_APPLY, 0, tr(sh, S_APPLY));
    }
    if (sh->detail_catalog) {
        return;
    }
    add(sh, R_HEADER, A_NONE, 0, "");
    r = add(sh, R_ITEM, A_REMOVE_KEEP, 0, tr(sh, S_REMOVE_KEEP));
    r->danger = true;
    if (p->type == GIII_SH_APP) {
        r = add(sh, R_ITEM, A_DELETE_SAVES, 0, tr(sh, S_DELETE_SAVES));
        r->danger = true;
        r = add(sh, R_ITEM, A_REMOVE_ALL, 0, tr(sh, S_REMOVE_ALL));
        r->danger = true;
    }
}

static void build_settings(giii_shell_t *sh)
{
    (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_SETTINGS));
    static const struct {
        uint8_t scr;
        int s;
    } k[] = {{GIII_SCR_DISPLAY, S_DISPLAY},   {GIII_SCR_SOUND, S_SOUND},
             {GIII_SCR_WIRELESS, S_WIRELESS}, {GIII_SCR_BATTERY, S_BATTERY},
             {GIII_SCR_LANGUAGE, S_LANGUAGE}, {GIII_SCR_ACCESS, S_ACCESS},
             {GIII_SCR_PRIVACY, S_PRIVACY},   {GIII_SCR_USB, S_USB},
             {GIII_SCR_STORAGE, S_STORAGE},   {GIII_SCR_DIAG, S_DIAG},
             {GIII_SCR_PROFILES, S_PROFILES}, {GIII_SCR_EXTENSIONS, S_EXTENSIONS},
             {GIII_SCR_RESET, S_RESET},       {GIII_SCR_RECOVERY, S_RECOVERY},
             {GIII_SCR_ABOUT, S_ABOUT}};
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        if (k[i].scr != GIII_SCR_EXTENSIONS || sh->ops.ext_item != NULL) {
            add(sh, R_ITEM, A_OPEN, k[i].scr, tr(sh, k[i].s));
        }
    }
}

static void value_row(giii_shell_t *sh, uint16_t action, int title, uint8_t v)
{
    giii_shell_row_t *r = add(sh, R_VALUE, action, 0, tr(sh, title));
    val(r, "%u%%", v);
}

static void toggle_row(giii_shell_t *sh, uint16_t action, int title, bool on)
{
    add(sh, R_TOGGLE, action, 0, tr(sh, title))->on = on;
}

static const char *wifi_text(const giii_shell_t *sh)
{
    static const int ids[] = {S_WIFI_OFF, S_WIFI_SEARCH, S_WIFI_ON, S_WIFI_LIMITED};
    return sh->st.airplane ? tr(sh, S_AIRPLANE) : tr(sh, ids[sh->st.wifi & 3]);
}

/* Settings > Extensions: what packages add, by extension point (#25). */
static void build_extensions(giii_shell_t *sh)
{
    (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_EXTENSIONS));
    static const struct {
        const char *point;
        int head;
    } k[] = {{"home.widget", S_EP_WIDGET}, {"launcher.provider", S_EP_LAUNCHER},
             {"settings.page", S_EP_PAGE}, {"file.viewer", S_EP_VIEWER},
             {"share.target", S_EP_SHARE}, {"input.method", S_EP_INPUT},
             {"background.job", S_EP_JOB}};
    bool any = false, launchers = false;
    for (size_t g = 0; g < sizeof(k) / sizeof(k[0]); g++) {
        bool head = false;
        giii_sh_ext_t e;
        for (uint32_t i = 0; i < 64 && sh->ops.ext_item(sh->ops.ctx, i, &e); i++) {
            if (strcmp(e.point, k[g].point) != 0) {
                continue;
            }
            if (!head) {
                add(sh, R_HEADER, A_NONE, 0, tr(sh, k[g].head));
                head = true;
                any = true;
            }
            giii_shell_row_t *r;
            if (e.launcher) {
                launchers = true;
                r = add(sh, R_ITEM, A_EXT_TRY, i, e.name);
                sub(r, "%s", tr(sh, S_EXT_TRY));
            } else if (e.page) {
                r = add(sh, R_ITEM, A_EXT_OPEN, i, e.name);
                sub(r, "%.64s", e.pkg);
            } else {
                char t[160];
                if (e.why[0] && !e.enabled) {
                    (void)snprintf(t, sizeof(t), tr(sh, S_EXT_OFF_WHY), e.name, e.why);
                } else {
                    (void)snprintf(t, sizeof(t), "%s", e.name);
                }
                add(sh, R_TOGGLE, A_EXT_TOGGLE, i, t)->on = e.enabled;
            }
        }
    }
    /* the widgets Home shows, in their order: tap one to move it up */
    giii_sh_ext_t e;
    for (int8_t pos = 0; sh->ops.widget_up != NULL && pos < 8; pos++) {
        for (uint32_t i = 0; i < 64 && sh->ops.ext_item(sh->ops.ctx, i, &e); i++) {
            if (e.home_pos != pos || strcmp(e.point, "home.widget") != 0)
                continue;
            if (pos == 0)
                add(sh, R_HEADER, A_NONE, 0, tr(sh, S_WIDGET_ORDER));
            giii_shell_row_t *r = add(sh, R_ITEM, pos > 0 ? A_WIDGET_UP : A_NONE, i, "");
            (void)snprintf(r->title, sizeof(r->title), "%d. %s", pos + 1, e.name);
            if (pos > 0)
                sub(r, "%s", tr(sh, S_WIDGET_UP));
        }
    }
    if (launchers) {
        add(sh, R_ITEM, A_LAUNCHER_OFF, 0, tr(sh, S_LAUNCHER_BUILTIN));
    }
    if (!any) {
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_EXT_NONE));
    }
}

static void build_simple(giii_shell_t *sh)
{
    giii_shell_row_t *r;
    switch (sh->scr) {
    case GIII_SCR_DISPLAY:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_DISPLAY));
        value_row(sh, A_BRIGHT, S_BRIGHTNESS, sh->prefs.brightness);
        toggle_row(sh, A_BIG, S_BIG_TEXT, sh->prefs.scale == 2);
        r = add(sh, R_ITEM, A_THEMES, 0, tr(sh, S_THEME));
        if (sh->prefs.theme[0]) {
            char name[72];
            find_pkg_name(sh, sh->prefs.theme, name, sizeof(name));
            val(r, "%.22s", name);
        } else {
            val(r, "%s", tr(sh, S_THEME_STD));
        }
        if (strcmp(sh->prefs.theme_prev, sh->prefs.theme) != 0) {
            add(sh, R_ITEM, A_THEME_PREV, 0, tr(sh, S_THEME_PREV));
        }
        break;
    case GIII_SCR_PROFILE_PLAN: {
        (void)snprintf(sh->title, sizeof(sh->title), "%s: %.80s", tr(sh, S_PLAN_TITLE),
                       sh->detail.name);
        static const struct {
            uint8_t status;
            int head;
        } groups[] = {{GIII_SH_PLAN_CHANGE, S_PLAN_CHANGES},
                      {GIII_SH_PLAN_YOURS, S_PLAN_YOURS},
                      {GIII_SH_PLAN_SKIPPED, S_PLAN_SKIPPED}};
        bool any_change = false;
        for (size_t g = 0; g < sizeof(groups) / sizeof(groups[0]); g++) {
            bool head = false;
            for (uint8_t i = 0; i < sh->nplan; i++) {
                const giii_sh_plan_row_t *p = &sh->plan[i];
                if (p->status != groups[g].status) {
                    continue;
                }
                if (!head) {
                    add(sh, R_HEADER, A_NONE, 0, tr(sh, groups[g].head));
                    head = true;
                }
                any_change = any_change || p->status == GIII_SH_PLAN_CHANGE;
                r = add(sh, R_ITEM, A_NONE, 0, p->label);
                if (p->status == GIII_SH_PLAN_SKIPPED) {
                    sub(r, "%.100s", p->to);
                } else if (p->status == GIII_SH_PLAN_YOURS) {
                    sub(r, "%.40s (%.40s)", p->from, p->to);
                } else {
                    sub(r, "%.40s → %.40s", p->from, p->to);
                }
            }
        }
        if (!any_change) {
            add(sh, R_TEXT, A_NONE, 0, tr(sh, S_PLAN_NONE));
        }
        if (sh->plan_trial) {
            r = add(sh, R_TEXT, A_NONE, 0, tr(sh, S_PLAN_TRIAL));
            r->sys = true;
        }
        if (any_change) {
            add(sh, R_BUTTON, A_PROFILE_ENABLE, 0, tr(sh, S_ENABLE));
        }
        add(sh, R_ITEM, A_CANCEL, 0, tr(sh, S_CANCEL));
        break;
    }
    case GIII_SCR_PROFILE_TRY: {
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_PROFILE_TRY));
        int left = (int)((sh->prof_try_until - sh->now + 999999) / 1000000);
        char msg[200];
        (void)snprintf(msg, sizeof(msg), tr(sh, S_PROFILE_TRY_TEXT), left > 0 ? left : 0);
        r = add(sh, R_TEXT, A_NONE, 0, msg);
        r->sys = true;
        r = add(sh, R_BUTTON, A_PROFILE_KEEP, 0, tr(sh, S_PROFILE_KEEP));
        r->sys = true;
        r = add(sh, R_BUTTON, A_PROFILE_UNDO, 0, tr(sh, S_THEME_UNDO));
        r->sys = true;
        break;
    }
    case GIII_SCR_PROFILES: {
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_PROFILES));
        add(sh, R_HEADER, A_NONE, 0, tr(sh, S_PROFILE_ACTIVE));
        char id[65];
        uint32_t n = 0;
        while (n < 8 && sh->ops.profile_active != NULL &&
               sh->ops.profile_active(sh->ops.ctx, n, id)) {
            char name[72];
            find_pkg_name(sh, id, name, sizeof(name));
            r = add(sh, R_ITEM, A_PROFILE_OFF, n, name);
            sub(r, "%s", tr(sh, S_PROFILE_OFF));
            n++;
        }
        if (n == 0) {
            add(sh, R_TEXT, A_NONE, 0, tr(sh, S_PROFILE_NONE));
        }
        if (sh->ops.settings_undo != NULL) {
            add(sh, R_ITEM, A_SETTINGS_UNDO, 0, tr(sh, S_UNDO_LAST));
        }
        break;
    }
    case GIII_SCR_EXTENSIONS:
        build_extensions(sh);
        break;
    case GIII_SCR_CHOOSER:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_CHOOSER));
        r = add(sh, R_TEXT, A_NONE, 0, sh->choose_what);
        r->sys = true;
        for (uint8_t i = 0; i < sh->nchoices; i++) {
            add(sh, R_ITEM, A_CHOOSE, i, sh->choices[i]);
        }
        add(sh, R_TOGGLE, A_CHOOSE_ALWAYS, 0, tr(sh, S_CHOOSE_ALWAYS))->on = sh->choose_always;
        add(sh, R_ITEM, A_CANCEL, 0, tr(sh, S_CANCEL));
        break;
    case GIII_SCR_LAUNCHER_TRY: {
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_LAUNCHER_TRY));
        int left = (int)((sh->launcher_until - sh->now + 999999) / 1000000);
        char msg[200];
        (void)snprintf(msg, sizeof(msg), tr(sh, S_LAUNCHER_TRY_TEXT), left > 0 ? left : 0);
        r = add(sh, R_TEXT, A_NONE, 0, msg);
        r->sys = true;
        r = add(sh, R_BUTTON, A_LAUNCHER_KEEP, 0, tr(sh, S_LAUNCHER_KEEP));
        r->sys = true;
        r = add(sh, R_BUTTON, A_LAUNCHER_UNDO, 0, tr(sh, S_THEME_UNDO));
        r->sys = true;
        break;
    }
    case GIII_SCR_THEME_TRY: {
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_THEME_TRY));
        int left = (int)((sh->try_until - sh->now + 999999) / 1000000);
        char msg[200];
        (void)snprintf(msg, sizeof(msg), tr(sh, S_THEME_TRY_TEXT), left > 0 ? left : 0);
        r = add(sh, R_TEXT, A_NONE, 0, msg);
        r->sys = true;
        add(sh, R_BUTTON, A_THEME_KEEP, 0, tr(sh, S_THEME_KEEP));
        r = add(sh, R_BUTTON, A_THEME_UNDO, 0, tr(sh, S_THEME_UNDO));
        r->sys = true; /* the way back stays legible whatever the theme does */
        add(sh, R_HEADER, A_NONE, 0, tr(sh, S_THEME_SAMPLE));
        r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_THEME_SAMPLE_ITEM));
        sub(r, "%s", sh->detail.name);
        r = add(sh, R_TOGGLE, A_NONE, 0, tr(sh, S_MUTE));
        r->on = true;
        r = add(sh, R_VALUE, A_NONE, 0, tr(sh, S_VOLUME));
        val(r, "%u", sh->prefs.volume);
        break;
    }
    case GIII_SCR_SOUND:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_SOUND));
        value_row(sh, A_VOLUME, S_VOLUME, sh->prefs.volume);
        toggle_row(sh, A_MUTE, S_MUTE, sh->prefs.muted);
        break;
    case GIII_SCR_WIRELESS:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_WIRELESS));
        r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_WIFI));
        val(r, "%.22s", wifi_text(sh));
        toggle_row(sh, A_AIRPLANE, S_AIRPLANE, sh->st.airplane);
        build_wifi(sh);
        if (sh->ops.wifi_join == NULL) {
            add(sh, R_TEXT, A_NONE, 0, tr(sh, S_WIFI_HINT));
        }
        break;
    case GIII_SCR_BATTERY:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_BATTERY));
        r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_BATTERY));
        if (sh->st.battery <= 100) {
            val(r, "%u%%", sh->st.battery);
        } else {
            val(r, "%s", tr(sh, S_UNKNOWN));
        }
        if (sh->st.charging) {
            add(sh, R_ITEM, A_NONE, 0, tr(sh, S_CHARGING));
        }
        if (sh->st.battery_low) {
            add(sh, R_TEXT, A_NONE, 0, tr(sh, S_BATT_LOW));
        }
        break;
    case GIII_SCR_LANGUAGE:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_LANGUAGE));
        add(sh, R_TOGGLE, A_LANG, GIII_LANG_JA, "日本語")->on = sh->prefs.lang == GIII_LANG_JA;
        add(sh, R_TOGGLE, A_LANG, GIII_LANG_EN, "English")->on = sh->prefs.lang == GIII_LANG_EN;
        break;
    case GIII_SCR_ACCESS:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_ACCESS));
        toggle_row(sh, A_BIG, S_BIG_TEXT, sh->prefs.scale == 2);
        toggle_row(sh, A_CONTRAST, S_CONTRAST, sh->prefs.high_contrast);
        toggle_row(sh, A_MOTION, S_MOTION, sh->prefs.reduced_motion);
        toggle_row(sh, A_LEFT, S_LEFT, sh->prefs.left_handed);
        toggle_row(sh, A_CONTROLLER, S_CONTROLLER, sh->prefs.controller_only);
        toggle_row(sh, A_MUTE, S_MUTE, sh->prefs.muted);
        break;
    case GIII_SCR_PRIVACY: {
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_PRIVACY));
        add(sh, R_HEADER, A_NONE, 0, tr(sh, S_IN_USE));
        r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_CAMERA));
        val(r, "%s", tr(sh, sh->st.camera_in_use ? S_IN_USE : S_NOT_IN_USE));
        r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_MIC));
        val(r, "%s", tr(sh, sh->st.mic_in_use ? S_IN_USE : S_NOT_IN_USE));
        giii_sh_app_perms_t ap;
        bool header = false;
        for (uint32_t i = 0; sh->ops.app_perms != NULL && sh->ops.app_perms(sh->ops.ctx, i, &ap);
             i++) {
            if (ap.running && ap.background) {
                if (!header) {
                    add(sh, R_HEADER, A_NONE, 0, tr(sh, S_BACKGROUND));
                    header = true;
                }
                r = add(sh, R_ITEM, A_STOP_APP, i, ap.app);
                val(r, "%s", tr(sh, S_STOP));
            }
        }
        add(sh, R_HEADER, A_NONE, 0, tr(sh, S_APP_PERMS));
        for (uint32_t i = 0; sh->ops.app_perms != NULL && sh->ops.app_perms(sh->ops.ctx, i, &ap);
             i++) {
            r = add(sh, R_ITEM, A_APP_PERMS, i, ap.app);
            perm_names(sh, ap.perms, r->sub, sizeof(r->sub));
        }
        break;
    }
    case GIII_SCR_APP_PERMS: {
        (void)snprintf(sh->title, sizeof(sh->title), "%.40s", sh->perms_app.app);
        static const struct {
            uint32_t bit;
            const char *ja, *en;
        } k[] = {{GIII_PERM_NETWORK, "ネットワーク", "Network"},
                 {GIII_PERM_BLUETOOTH, "Bluetooth", "Bluetooth"},
                 {GIII_PERM_CAMERA, "カメラ", "Camera"},
                 {GIII_PERM_MICROPHONE, "マイク", "Microphone"},
                 {GIII_PERM_EXTERNAL_BUS, "拡張ポート", "Expansion port"},
                 {GIII_PERM_SHARED_FILES, "共有ファイル", "Shared files"},
                 {GIII_PERM_BACKGROUND, "バックグラウンド", "Background"}};
        for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
            if (sh->perms_app.perms & k[i].bit) {
                add(sh, R_TOGGLE, A_REVOKE, k[i].bit,
                    sh->prefs.lang == GIII_LANG_EN ? k[i].en : k[i].ja)
                    ->on = true;
            }
        }
        if (sh->nrows == 0) {
            add(sh, R_TEXT, A_NONE, 0, tr(sh, S_NONE));
        }
        break;
    }
    case GIII_SCR_USB: {
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_USB));
        r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_USB_STATE));
        val(r, "%s",
            tr(sh, sh->st.usb_link >= 3   ? S_USB_DEV
                   : sh->st.usb_link == 2 ? S_USB_PAIRED
                                          : S_USB_NONE));
        if (sh->st.usb_modes == 0 || sh->st.usb_mode == 1 /* sync */) {
            toggle_row(sh, A_USB_DRIVE, S_USB_DRIVE, sh->st.usb_exposed && !sh->st.sd_exported);
            sh->rows[sh->nrows - 1].disabled = sh->st.sd_exported;
            if (sh->ops.sd_drive != NULL) {
                r = add(sh, R_ITEM, sh->st.sd_exported ? A_SD_EXPORT_STOP : A_SD_EXPORT, 0,
                        tr(sh, sh->st.sd_exported ? S_SD_EXPORT_STOP : S_SD_EXPORT));
                r->danger = !sh->st.sd_exported;
                r->disabled = !sh->st.sd_exported && !sh->st.sd_present;
                sub(r, "%s", tr(sh, S_SD_EXPORT_WARN));
            }
        }
        if (sh->st.usb_modes != 0 && sh->ops.usb_mode != NULL) {
            static const int names[] = {S_USBM_CHARGE, S_USBM_SYNC, S_USBM_CONTROLLER, S_USBM_MIDI,
                                        S_USBM_HOST};
            static const int subs[] = {S_USBM_CHARGE_SUB, S_USBM_SYNC_SUB, S_USBM_CONTROLLER_SUB,
                                       S_USBM_MIDI_SUB, S_USBM_HOST_SUB};
            add(sh, R_HEADER, A_NONE, 0, tr(sh, S_USB_MODE));
            for (uint8_t m = 0; m < 5; m++) {
                if (!(sh->st.usb_modes & (1u << m))) {
                    continue;
                }
                r = add(sh, R_ITEM, A_USB_MODE, m, tr(sh, names[m]));
                sub(r, "%s", tr(sh, subs[m]));
                if (sh->st.usb_mode == m) {
                    val(r, "%s", tr(sh, S_USB_IN_USE));
                }
            }
            if (sh->st.usb_sending) {
                r = add(sh, R_TEXT, A_NONE, 0, tr(sh, S_USB_SENDING));
                r->sys = true;
            }
        }
        break;
    }
    case GIII_SCR_STORAGE:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_STORAGE));
        r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_SD));
        sub(r, "%s", tr(sh, sh->st.sd_present ? S_SD_YES : S_SD_NO));
        r = add(sh, R_ITEM, A_NONE, 0, tr(sh, S_FREE));
        val(r, "%u / %u KB", (unsigned)(sh->st.free_bytes / 1024),
            (unsigned)(sh->st.total_bytes / 1024));
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_BACKUP_HINT));
        if (sh->ops.file_item != NULL) {
            add(sh, R_BUTTON, A_OPEN, GIII_SCR_PICKER, tr(sh, S_PICKER));
        }
        if (sh->ops.sd_format != NULL) {
            /* Offered without a mounted card too: that is how an unreadable one is fixed. */
            r = add(sh, R_ITEM, A_SD_FORMAT, 0, tr(sh, S_SD_FORMAT));
            r->danger = true;
            r->disabled = sh->st.sd_exported;
            sub(r, "%s", tr(sh, S_SD_FORMAT_SUB));
        }
        break;
    case GIII_SCR_PICKER: {
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_PICKER));
        giii_sh_file_t file;
        if (sh->file_page > 0)
            add(sh, R_BUTTON, A_FILE_PAGE, sh->file_page - 1, tr(sh, S_BACK));
        for (uint32_t i = 0; i < GIII_SHELL_MAX_ROWS - 2; i++) {
            uint32_t index = sh->file_page * (GIII_SHELL_MAX_ROWS - 2) + i;
            int err = sh->ops.file_item != NULL ? sh->ops.file_item(sh->ops.ctx, index, &file)
                                                : GIII_ERR_UNSUPPORTED;
            if (err != 0) {
                if (i == 0)
                    add(sh, R_TEXT, A_NONE, 0, tr(sh, S_NONE));
                if (err != GIII_ERR_NOT_FOUND && i == 0)
                    giii_shell_notify(sh, err, "sd");
                break;
            }
            (void)snprintf(sh->picker_paths[i], sizeof(sh->picker_paths[i]), "%s", file.path);
            r = add(sh, R_ITEM, A_FILE, i, file.name);
            sub(r, "%.143s", file.path);
        }
        uint32_t next = (sh->file_page + 1) * (GIII_SHELL_MAX_ROWS - 2);
        if (sh->ops.file_item != NULL && sh->ops.file_item(sh->ops.ctx, next, &file) == GIII_OK)
            add(sh, R_BUTTON, A_FILE_PAGE, sh->file_page + 1, tr(sh, S_NEXT));
        break;
    }
    case GIII_SCR_HARDWARE: {
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_HARDWARE));
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_HARDWARE_NOTE));
        char name[48], state[64];
        for (uint32_t i = 0; sh->ops.hardware_item != NULL && i < GIII_SHELL_MAX_ROWS - 1 &&
                             sh->ops.hardware_item(sh->ops.ctx, i, name, state);
             i++) {
            r = add(sh, R_ITEM, sh->ops.hardware_check != NULL ? A_HW_CHECK : A_NONE, i, name);
            sub(r, "%s", state);
        }
        break;
    }
    case GIII_SCR_DIAG: {
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_DIAG));
        char text[sizeof(r->title)];
        size_t n =
            sh->ops.diagnostics != NULL ? sh->ops.diagnostics(sh->ops.ctx, text, sizeof(text)) : 0;
        add(sh, R_TEXT, A_NONE, 0, n > 0 ? text : tr(sh, S_NONE));
        add(sh, R_TEXT, A_NONE, 0, tr(sh, S_DIAG_NOTE));
        add(sh, R_BUTTON, A_EXPORT, 0, tr(sh, S_EXPORT));
        if (sh->ops.hardware_item != NULL)
            add(sh, R_ITEM, A_OPEN, GIII_SCR_HARDWARE, tr(sh, S_HARDWARE));
        break;
    }
    case GIII_SCR_RESET:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_RESET));
        add(sh, R_ITEM, A_RESET_KEEP, 0, tr(sh, S_RESET_KEEP))->danger = true;
        add(sh, R_ITEM, A_RESET_ALL, 0, tr(sh, S_RESET_ALL))->danger = true;
        break;
    case GIII_SCR_RECOVERY:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_RECOVERY));
        add(sh, R_ITEM, A_OPEN, GIII_SCR_DIAG, tr(sh, S_DIAG));
        add(sh, R_ITEM, A_RESET_KEEP, 0, tr(sh, S_RESET_KEEP))->danger = true;
        add(sh, R_ITEM, A_RESET_ALL, 0, tr(sh, S_RESET_ALL))->danger = true;
        add(sh, R_ITEM, A_RECOVERY_BOOT, 0, tr(sh, S_RECOVERY_BOOT));
        break;
    case GIII_SCR_ABOUT:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_ABOUT));
        r = add(sh, R_ITEM, A_NONE, 0, "GiiiCon");
        sub(r, "%s", tr(sh, S_SYSTEM));
        break;
    case GIII_SCR_QUICK:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_QUICK));
        value_row(sh, A_VOLUME, S_VOLUME, sh->prefs.volume);
        value_row(sh, A_BRIGHT, S_BRIGHTNESS, sh->prefs.brightness);
        toggle_row(sh, A_MUTE, S_MUTE, sh->prefs.muted);
        toggle_row(sh, A_AIRPLANE, S_AIRPLANE, sh->st.airplane);
        r = add(sh, R_ITEM, A_OPEN, GIII_SCR_BATTERY, tr(sh, S_BATTERY));
        if (sh->st.battery <= 100) {
            val(r, "%u%%", sh->st.battery);
        }
        r = add(sh, R_ITEM, A_OPEN, GIII_SCR_NOTIFY, tr(sh, S_NOTIFY));
        val(r, "%u", sh->nnotes);
        break;
    case GIII_SCR_NOTIFY:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", tr(sh, S_NOTIFY));
        for (uint8_t k = sh->nnotes; k > 0; k--) { /* newest first: it is what just happened */
            uint8_t i = (uint8_t)(k - 1);
            add(sh, R_ITEM, A_NOTE, i, sh->notes[i].text)->danger = sh->notes[i].level == 2;
        }
        if (sh->nnotes == 0) {
            add(sh, R_TEXT, A_NONE, 0, tr(sh, S_NONE));
        }
        break;
    case GIII_SCR_CONFIRM:
        (void)snprintf(sh->title, sizeof(sh->title), "%s", sh->confirm_what);
        if (sh->confirm_action == A_SD_EXPORT || sh->confirm_action == A_SD_FORMAT ||
            sh->confirm_action == A_NATIVE_ENABLE || sh->confirm_action == A_GET_REPLACE) {
            add(sh, R_TEXT, A_NONE, 0,
                tr(sh, sh->confirm_action == A_SD_EXPORT     ? S_SD_EXPORT_WARN
                       : sh->confirm_action == A_SD_FORMAT   ? S_SD_FORMAT_WARN
                       : sh->confirm_action == A_GET_REPLACE ? S_REPLACE_WARN
                                                             : S_NATIVE_ENABLE_WARN));
        }
        add(sh, R_TEXT, A_NONE, 0,
            tr(sh, sh->confirm_step != 0                ? S_CONFIRM_2
                   : sh->confirm_action == A_GET_NATIVE ? S_NATIVE_WARN
                                                        : S_CONFIRM_1));
        /* Step 2's "do it" is where step 1's "cancel" was: a double tap cannot confirm. */
        if (sh->confirm_step == 0) {
            add(sh, R_BUTTON, A_CANCEL, 0, tr(sh, S_CANCEL));
            add(sh, R_BUTTON, A_CONFIRM_NEXT, 0, tr(sh, S_NEXT))->danger = true;
        } else {
            add(sh, R_BUTTON, A_CONFIRM_DO, 0, tr(sh, S_DO_IT))->danger = true;
            add(sh, R_BUTTON, A_CANCEL, 0, tr(sh, S_CANCEL));
        }
        break;
    default:
        break;
    }
}

static void rebuild(giii_shell_t *sh)
{
    if (sh->ops.status != NULL) {
        sh->ops.status(sh->ops.ctx, &sh->st);
    }
    if (sh->ops.sd_exported != NULL) {
        sh->st.sd_exported = sh->ops.sd_exported(sh->ops.ctx);
    }
    sh->nrows = 0;
    sh->title[0] = '\0';
    switch (sh->scr) {
    case GIII_SCR_FIRST_RUN:
        build_first_run(sh);
        break;
    case GIII_SCR_HOME:
        build_home(sh);
        break;
    case GIII_SCR_LIBRARY:
        build_library(sh);
        break;
    case GIII_SCR_CATALOG:
        build_catalog(sh);
        break;
    case GIII_SCR_DETAIL:
        build_detail(sh);
        break;
    case GIII_SCR_SETTINGS:
        build_settings(sh);
        break;
    case GIII_SCR_KEYBOARD:
        (void)snprintf(sh->title, sizeof(sh->title), "%s",
                       tr(sh, sh->kb_purpose == 1   ? S_WIFI_SSID
                              : sh->kb_purpose == 2 ? S_WIFI_PASSWORD
                                                    : S_SEARCH));
        break;
    default:
        build_simple(sh);
        break;
    }
    bool vis = sh->scr == GIII_SCR_HOME;
    if (vis != sh->home_vis && sh->ops.home_visible != NULL) {
        sh->ops.home_visible(sh->ops.ctx, vis); /* widgets run only while Home is on screen */
    }
    sh->home_vis = vis;
    lay_t bounds[GIII_SHELL_MAX_ROWS];
    int16_t maximum = (int16_t)(layout(sh, bounds) - (content_bottom(sh) - content_top(sh)));
    if (sh->wifi_show_results && sh->nwifi > 0 &&
        (sh->scr == GIII_SCR_WIRELESS || (sh->scr == GIII_SCR_FIRST_RUN && sh->fr_step == 3))) {
        for (uint8_t i = 0; i < sh->nrows; i++) {
            if (sh->rows[i].action == A_WIFI_AP) {
                sh->focus = i;
                sh->scroll = bounds[i].y;
                break;
            }
        }
        sh->wifi_show_results = false;
    }
    if (maximum < 0)
        maximum = 0;
    if (sh->scroll > maximum)
        sh->scroll = maximum;
    if (sh->focus >= sh->nrows) {
        sh->focus = sh->nrows ? (uint8_t)(sh->nrows - 1) : 0;
    }
    if (sh->nrows > 0 && sh->rows[sh->focus].action == A_NONE) {
        for (uint8_t i = 0; i < sh->nrows; i++) { /* a controller always lands on something */
            if (sh->rows[i].action != A_NONE) {
                sh->focus = i;
                break;
            }
        }
    }
    sh->dirty = true;
}

/* --- navigation ---------------------------------------------------------------------------- */

static void save_prefs(giii_shell_t *sh)
{
    if (sh->ops.save != NULL) {
        sh->ops.save(sh->ops.ctx, "shell.prefs", &sh->prefs, sizeof(sh->prefs));
    }
}

static void sound(giii_shell_t *sh, uint8_t which)
{
    if (!sh->prefs.muted && sh->ops.ui_sound != NULL) {
        sh->ops.ui_sound(sh->ops.ctx, which);
    }
}

static void changed(giii_shell_t *sh, const char *key, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
static void changed(giii_shell_t *sh, const char *key, const char *fmt, ...)
{
    if (sh->ops.setting_changed == NULL) {
        return;
    }
    char v[80];
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(v, sizeof(v), fmt, ap);
    va_end(ap);
    sh->ops.setting_changed(sh->ops.ctx, key, v);
}

static const char *tf(bool b)
{
    return b ? "true" : "false";
}

static void start_anim(giii_shell_t *sh)
{
    sh->anim = themed(sh) && sh->style.transition != 0 && sh->style.anim_ms != 0 &&
               !sh->prefs.reduced_motion;
    sh->anim_t0 = sh->now;
}

/* --- themes (#23) ---------------------------------------------------------------------------- */

static void note(giii_shell_t *sh, uint8_t level, int action, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static void back(giii_shell_t *sh);
static void go(giii_shell_t *sh, uint8_t scr, uint32_t arg);

/* Loads the style of `id` ("" built-in). false: it did not load (style is the built-in one). */
static bool load_style(giii_shell_t *sh, const char *id, char *why, size_t why_len, int *err)
{
    giii_shell_default_style(&sh->style);
    sh->themed = false;
    *err = 0;
    if (id[0] == '\0' || sh->ops.theme_style == NULL) {
        return id[0] == '\0';
    }
    giii_shell_style_t st;
    giii_shell_default_style(&st);
    *err = sh->ops.theme_style(sh->ops.ctx, id, &st, why, why_len);
    if (*err != 0) {
        if (sh->ops.theme_style != NULL) {
            char ignore[8];
            (void)sh->ops.theme_style(sh->ops.ctx, "", &sh->style, ignore, sizeof(ignore));
        }
        return false;
    }
    sh->style = st;
    sh->themed = true;
    return true;
}

static void theme_commit(giii_shell_t *sh, const char *id)
{
    if (strcmp(sh->prefs.theme, id) != 0) {
        (void)snprintf(sh->prefs.theme_prev, sizeof(sh->prefs.theme_prev), "%s", sh->prefs.theme);
    }
    (void)snprintf(sh->prefs.theme, sizeof(sh->prefs.theme), "%s", id);
    sh->prefs.theme_pending[0] = '\0';
    save_prefs(sh);
    changed(sh, "shell.theme", "%s", id);
    if (sh->ops.apply_theme != NULL) {
        (void)sh->ops.apply_theme(sh->ops.ctx, id);
    }
}

/* The committed theme again, after a trial that was not kept. */
static void theme_revert(giii_shell_t *sh, bool tell)
{
    char why[96];
    int err;
    if (!load_style(sh, sh->prefs.theme, why, sizeof(why), &err) && err != GIII_ERR_UNAVAILABLE &&
        sh->prefs.theme[0]) {
        sh->prefs.theme[0] = '\0'; /* the old one broke meanwhile: the built-in look */
    }
    sh->prefs.theme_pending[0] = '\0';
    save_prefs(sh);
    if (tell) {
        note(sh, 0, 0, "%s", tr(sh, S_THEME_REVERTED));
    }
}

/* Try a theme: it shows right away, and stays only if the owner keeps it in time. */
static void theme_try(giii_shell_t *sh, const char *id)
{
    char why[96] = "";
    int err;
    if (id[0] == '\0') { /* the built-in look is always legible: no trial */
        (void)load_style(sh, "", why, sizeof(why), &err);
        theme_commit(sh, "");
        rebuild(sh);
        return;
    }
    if (!load_style(sh, id, why, sizeof(why), &err)) {
        theme_revert(sh, false);
        note(sh, 2, GIII_SCR_LIBRARY, tr(sh, S_THEME_BROKEN), sh->detail.name);
        rebuild(sh);
        return;
    }
    (void)snprintf(sh->prefs.theme_pending, sizeof(sh->prefs.theme_pending), "%s", id);
    save_prefs(sh); /* a power cut during the trial brings the old theme back */
    sh->try_until = sh->now + GIII_THEME_TRY_US;
    go(sh, GIII_SCR_THEME_TRY, 0);
}

static void theme_end_trial(giii_shell_t *sh, bool keep)
{
    if (keep) {
        char id[65];
        (void)snprintf(id, sizeof(id), "%s", sh->prefs.theme_pending);
        theme_commit(sh, id);
    } else {
        theme_revert(sh, true);
    }
    if (sh->scr == GIII_SCR_THEME_TRY) {
        back(sh);
    }
}

static void profile_end_trial(giii_shell_t *sh, bool keep)
{
    sh->prof_trial = false;
    if (sh->ops.profile_end_trial != NULL) {
        (void)sh->ops.profile_end_trial(sh->ops.ctx, keep);
    }
    if (!keep) {
        note(sh, 0, 0, "%s", tr(sh, S_PROFILE_REVERTED));
    }
    if (sh->scr == GIII_SCR_PROFILE_TRY) {
        back(sh);
    }
}

static void launcher_end_trial(giii_shell_t *sh, bool keep)
{
    sh->launcher_trial = false;
    if (sh->ops.launcher_end != NULL) {
        (void)sh->ops.launcher_end(sh->ops.ctx, keep);
    }
    if (!keep) {
        note(sh, 0, 0, "%s", tr(sh, S_LAUNCHER_REVERTED));
    }
}

/* The chooser closes without an answer: nothing is sent. */
static void choose_cancel(giii_shell_t *sh)
{
    if (sh->choosing) {
        sh->choosing = false;
        if (sh->ops.chosen != NULL) {
            sh->ops.chosen(sh->ops.ctx, -1, false);
        }
    }
}

static void go(giii_shell_t *sh, uint8_t scr, uint32_t arg)
{
    sh->secret_reveal = false;
    sh->secret_until = 0;
    if (scr == GIII_SCR_KEYBOARD) {
        sh->kb_page = 0;
        sh->kb_cycle = 0;
        if (sh->kb_purpose == 2 && sh->kb_layout == 1)
            sh->kb_layout = 0; /* a password has no kana key */
    }
    if (sh->scr == GIII_SCR_KEYBOARD && scr != GIII_SCR_KEYBOARD) {
        if (sh->ops.text_session != NULL)
            sh->ops.text_session(sh->ops.ctx, false, false);
        memset(sh->kb_text, 0, sizeof(sh->kb_text));
        memset(sh->wifi_ssid, 0, sizeof(sh->wifi_ssid));
        sh->kb_purpose = 0;
    }
    if (sh->depth < GIII_SHELL_STACK) {
        sh->stack[sh->depth++] = (frame_t){sh->scr, sh->focus, sh->scroll, sh->arg};
    }
    sh->scr = scr;
    sh->arg = arg;
    sh->focus = 0;
    sh->scroll = 0;
    start_anim(sh);
    rebuild(sh);
}

static void back(giii_shell_t *sh)
{
    sh->secret_reveal = false;
    sh->secret_until = 0;
    if (sh->scr == GIII_SCR_KEYBOARD) {
        if (sh->ops.text_session != NULL)
            sh->ops.text_session(sh->ops.ctx, false, false);
        memset(sh->kb_text, 0, sizeof(sh->kb_text));
        memset(sh->wifi_ssid, 0, sizeof(sh->wifi_ssid));
        sh->kb_purpose = 0;
    }
    if (sh->scr == GIII_SCR_PICKER && sh->picking) {
        sh->picking = false;
        if (sh->ops.file_chosen != NULL)
            (void)sh->ops.file_chosen(sh->ops.ctx, NULL);
    }
    if (sh->scr == GIII_SCR_THEME_TRY && sh->prefs.theme_pending[0]) {
        theme_revert(sh, true); /* Back on a trial = do not keep it */
    }
    if (sh->scr == GIII_SCR_PROFILE_TRY && sh->prof_trial) {
        sh->prof_trial = false; /* Back on a profile trial = do not keep it */
        if (sh->ops.profile_end_trial != NULL) {
            (void)sh->ops.profile_end_trial(sh->ops.ctx, false);
        }
        note(sh, 0, 0, "%s", tr(sh, S_PROFILE_REVERTED));
    }
    if (sh->scr == GIII_SCR_LAUNCHER_TRY && sh->launcher_trial) {
        launcher_end_trial(sh, false); /* Back on the trial = do not keep it */
    }
    if (sh->scr == GIII_SCR_CHOOSER) {
        choose_cancel(sh);
    }
    sound(sh, GIII_UI_BACK);
    if (sh->scr == GIII_SCR_FIRST_RUN) {
        if (sh->fr_step > 0) {
            sh->fr_step--;
        }
        rebuild(sh);
        return;
    }
    if (sh->depth == 0) {
        sh->scr = GIII_SCR_HOME;
    } else {
        frame_t f = sh->stack[--sh->depth];
        sh->scr = f.screen;
        sh->focus = f.focus;
        sh->scroll = f.scroll;
        sh->arg = f.arg;
    }
    rebuild(sh);
}

void giii_shell_choose(giii_shell_t *sh, const char *what, const char names[][48], uint8_t n)
{
    choose_cancel(sh); /* one question at a time: an older one is answered "no" */
    sh->nchoices = n < GIII_SH_CHOICES ? n : GIII_SH_CHOICES;
    for (uint8_t i = 0; i < sh->nchoices; i++) {
        (void)snprintf(sh->choices[i], sizeof(sh->choices[i]), "%s", names[i]);
    }
    (void)snprintf(sh->choose_what, sizeof(sh->choose_what), "%s", what != NULL ? what : "");
    sh->choose_always = false;
    if (sh->nchoices == 0) {
        if (sh->ops.chosen != NULL) {
            sh->ops.chosen(sh->ops.ctx, -1, false);
        }
        note(sh, 1, 0, "%s", tr(sh, S_CHOOSE_NONE));
        rebuild(sh);
        return;
    }
    sh->choosing = true;
    if (sh->scr == GIII_SCR_CHOOSER) {
        rebuild(sh);
    } else {
        go(sh, GIII_SCR_CHOOSER, 0);
    }
}

bool giii_shell_open(giii_shell_t *sh, uint8_t screen)
{
    if (sh->scr == GIII_SCR_FIRST_RUN || sh->launcher_trial ||
        (screen != GIII_SCR_LIBRARY && screen != GIII_SCR_CATALOG && screen != GIII_SCR_SETTINGS)) {
        return false;
    }
    giii_shell_home(sh);
    if (screen == GIII_SCR_LIBRARY) {
        sh->lib_filter = -1;
    }
    go(sh, screen, 0);
    return true;
}

void giii_shell_pick(giii_shell_t *sh)
{
    if (sh == NULL || sh->ops.file_item == NULL)
        return;
    sh->picking = true;
    sh->file_page = 0;
    go(sh, GIII_SCR_PICKER, 0);
}

void giii_shell_home(giii_shell_t *sh)
{
    sh->secret_reveal = false;
    sh->secret_until = 0;
    if (sh->scr == GIII_SCR_FIRST_RUN) {
        return; /* setup is short and has no destructive step: HOME keeps you in it */
    }
    if (sh->prefs.theme_pending[0]) {
        theme_revert(sh, true); /* HOME always lands on something legible */
    }
    if (sh->prof_trial) {
        profile_end_trial(sh, false); /* and on settings that still work */
    }
    choose_cancel(sh);
    if (sh->ops.text_session != NULL)
        sh->ops.text_session(sh->ops.ctx, false, false);
    memset(sh->kb_text, 0, sizeof(sh->kb_text));
    memset(sh->wifi_ssid, 0, sizeof(sh->wifi_ssid));
    sh->kb_purpose = 0;
    if (sh->picking && sh->ops.file_chosen != NULL)
        (void)sh->ops.file_chosen(sh->ops.ctx, NULL);
    sh->picking = false;
    sh->depth = 0;
    /* a replacement Home on trial: HOME is where the owner keeps it or goes back */
    sh->scr = sh->launcher_trial ? GIII_SCR_LAUNCHER_TRY : GIII_SCR_HOME;
    sh->focus = 0;
    sh->scroll = 0;
    rebuild(sh);
}

static void note(giii_shell_t *sh, uint8_t level, int action, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static void note(giii_shell_t *sh, uint8_t level, int action, const char *fmt, ...)
{
    if (sh->nnotes == GIII_SHELL_NOTES) {
        memmove(&sh->notes[0], &sh->notes[1], sizeof(sh->notes[0]) * (GIII_SHELL_NOTES - 1));
        sh->nnotes--;
    }
    giii_shell_note_t *n = &sh->notes[sh->nnotes++];
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(n->text, sizeof(n->text), fmt, ap);
    utf8_trim(n->text, sizeof(n->text));
    va_end(ap);
    n->level = level;
    n->action = action;
    sh->dirty = true;
    sound(sh, GIII_UI_NOTIFY);
}

void giii_shell_set_prefs(giii_shell_t *sh, const giii_shell_prefs_t *p)
{
    char before[65];
    (void)snprintf(before, sizeof(before), "%s", sh->prefs.theme);
    char pending[65];
    (void)snprintf(pending, sizeof(pending), "%s", sh->prefs.theme_pending);
    sh->prefs = *p;
    (void)snprintf(sh->prefs.theme_pending, sizeof(sh->prefs.theme_pending), "%s", pending);
    if (sh->prefs.scale != 2) {
        sh->prefs.scale = 1;
    }
    if (strcmp(before, sh->prefs.theme) != 0 && !pending[0]) {
        char why[96];
        int err;
        if (!load_style(sh, sh->prefs.theme, why, sizeof(why), &err) &&
            err != GIII_ERR_UNAVAILABLE && sh->prefs.theme[0]) {
            note(sh, 2, GIII_SCR_LIBRARY, tr(sh, S_THEME_BROKEN), sh->prefs.theme);
            sh->prefs.theme[0] = '\0';
        }
    }
    save_prefs(sh);
    sh->scroll = 0;
    rebuild(sh);
}

/* People get a sentence and a way out, not an error code. */
void giii_shell_notify(giii_shell_t *sh, int err, const char *what)
{
    const char *w = what != NULL ? what : "";
    if (strcmp(w, "sd") == 0) {
        note(sh, 1, GIII_SCR_STORAGE, "%s", tr(sh, S_N_SD));
    } else if (strcmp(w, "launcher") == 0) {
        /* a replacement Home failed, or was on trial over a restart: the built-in one is back */
        note(sh, err != 0 ? 1 : 0, GIII_SCR_EXTENSIONS, "%s",
             tr(sh, err != 0 ? S_LAUNCHER_FAILED : S_LAUNCHER_REVERTED));
    } else if (strcmp(w, "battery") == 0) {
        note(sh, 1, GIII_SCR_BATTERY, "%s", tr(sh, S_BATT_LOW));
    } else if (strcmp(w, "network") == 0 || err == GIII_ERR_UNAVAILABLE ||
               err == GIII_ERR_TIMEOUT) {
        note(sh, 1, GIII_SCR_WIRELESS, "%s", tr(sh, S_N_NETWORK));
    } else if (err == GIII_ERR_CORRUPT) {
        note(sh, 2, GIII_SCR_LIBRARY, tr(sh, S_N_BROKEN), w);
    } else if (err == GIII_ERR_DENIED) {
        note(sh, 2, GIII_SCR_LIBRARY, tr(sh, S_N_SIGNATURE), w);
    } else if (err == GIII_ERR_NO_SPACE) {
        note(sh, 2, GIII_SCR_STORAGE, "%s", tr(sh, S_N_SPACE));
    } else if (err != 0) {
        note(sh, 2, 0, tr(sh, S_N_FAILED), w);
    } else {
        note(sh, 0, 0, tr(sh, S_N_DONE), w);
    }
    if (sh->scr == GIII_SCR_HOME || sh->scr == GIII_SCR_NOTIFY) {
        rebuild(sh);
    }
}

/* `get` only starts the download: say so, not "done" (the result is notified later). */
static void notify_get(giii_shell_t *sh, int err, const char *name)
{
    if (err == 0)
        note(sh, 0, 0, tr(sh, S_N_GETTING), name);
    else
        giii_shell_notify(sh, err, name);
}

static void push_recent(giii_shell_t *sh, const char *id)
{
    int at = 3;
    for (int i = 0; i < 4; i++) {
        if (strcmp(sh->prefs.recent[i], id) == 0) {
            at = i;
        }
    }
    memmove(&sh->prefs.recent[1], &sh->prefs.recent[0], sizeof(sh->prefs.recent[0]) * (size_t)at);
    (void)snprintf(sh->prefs.recent[0], sizeof(sh->prefs.recent[0]), "%s", id);
    save_prefs(sh);
}

static void launch(giii_shell_t *sh, const char *id)
{
    int err = sh->ops.launch != NULL ? sh->ops.launch(sh->ops.ctx, id) : GIII_ERR_UNSUPPORTED;
    if (err == 0) {
        push_recent(sh, id);
    } else {
        giii_shell_notify(sh, err, id);
    }
    rebuild(sh);
}

static void fetch_about(giii_shell_t *sh)
{
    sh->detail_about[0] = '\0';
    if (sh->ops.pkg_about != NULL && !sh->ops.pkg_about(sh->ops.ctx, sh->detail.id, sh->prefs.lang,
                                                        sh->detail_about, sizeof(sh->detail_about)))
        sh->detail_about[0] = '\0';
}

static void refresh_detail(giii_shell_t *sh)
{
    giii_sh_pkg_t p;
    for (uint32_t i = 0; sh->ops.installed != NULL && sh->ops.installed(sh->ops.ctx, i, &p); i++) {
        if (strcmp(p.id, sh->detail.id) == 0) {
            sh->detail = p;  /* its own update flag: an installed update clears it */
            fetch_about(sh); /* an update may say something new */
            return;
        }
    }
    sh->detail.installed = false;
    sh->detail.update_available = false;
}

void giii_shell_packages_changed(giii_shell_t *sh)
{
    if (sh->scr == GIII_SCR_DETAIL) {
        refresh_detail(sh);
    }
    rebuild(sh);
}

static void confirm(giii_shell_t *sh, uint16_t action, const char *what)
{
    sh->confirm_step = 0;
    sh->confirm_action = action;
    (void)snprintf(sh->confirm_what, sizeof(sh->confirm_what), "%.143s", what);
    sh->confirm_t = sh->now;
    go(sh, GIII_SCR_CONFIRM, 0);
}

static void destructive(giii_shell_t *sh, uint16_t action)
{
    int err = 0;
    const char *id = sh->detail.id;
    switch (action) {
    case A_SD_EXPORT:
        err = sh->ops.sd_drive != NULL ? sh->ops.sd_drive(sh->ops.ctx, true) : GIII_ERR_UNSUPPORTED;
        break;
    case A_SD_FORMAT:
        err = sh->ops.sd_format != NULL ? sh->ops.sd_format(sh->ops.ctx) : GIII_ERR_UNSUPPORTED;
        break;
    case A_NATIVE_ENABLE:
        err = sh->ops.native_enable != NULL ? sh->ops.native_enable(sh->ops.ctx, id)
                                            : GIII_ERR_UNSUPPORTED;
        break;
    case A_REMOVE_KEEP:
    case A_REMOVE_ALL:
        err = sh->ops.uninstall != NULL
                  ? sh->ops.uninstall(sh->ops.ctx, id, action == A_REMOVE_KEEP)
                  : GIII_ERR_UNSUPPORTED;
        if (err == 0) {
            for (int i = 0; i < 6; i++) {
                if (strcmp(sh->prefs.favorites[i], id) == 0) {
                    sh->prefs.favorites[i][0] = '\0';
                }
            }
            for (int i = 0; i < 4; i++) {
                if (strcmp(sh->prefs.recent[i], id) == 0) {
                    sh->prefs.recent[i][0] = '\0';
                }
            }
            if (strcmp(sh->prefs.theme, id) == 0) {
                char why[8];
                sh->prefs.theme[0] = '\0';
                (void)load_style(sh, "", why, sizeof(why), &err);
                err = 0;
            }
            if (strcmp(sh->prefs.theme_prev, id) == 0) {
                sh->prefs.theme_prev[0] = '\0';
            }
            save_prefs(sh);
        }
        break;
    case A_DELETE_SAVES:
        err = sh->ops.delete_saves != NULL ? sh->ops.delete_saves(sh->ops.ctx, id)
                                           : GIII_ERR_UNSUPPORTED;
        break;
    case A_GET_NATIVE:
        err = sh->ops.native_consent != NULL ? sh->ops.native_consent(sh->ops.ctx, id)
                                             : GIII_ERR_UNSUPPORTED;
        if (err == 0) {
            err = sh->ops.get != NULL ? sh->ops.get(sh->ops.ctx, id) : GIII_ERR_UNSUPPORTED;
        }
        break;
    case A_GET_REPLACE:
        err = sh->ops.get_replace != NULL ? sh->ops.get_replace(sh->ops.ctx, id)
                                          : GIII_ERR_UNSUPPORTED;
        break;
    case A_RESET_KEEP:
    case A_RESET_ALL:
        err = sh->ops.factory_reset != NULL
                  ? sh->ops.factory_reset(sh->ops.ctx, action == A_RESET_KEEP)
                  : GIII_ERR_UNSUPPORTED;
        if (err == 0) {
            giii_shell_prefs_t p = {
                .lang = sh->prefs.lang, .scale = 1, .volume = 60, .brightness = 70};
            sh->prefs = p; /* first run again, in the language we were using */
            save_prefs(sh);
        }
        break;
    default:
        break;
    }
    if (action == A_GET_NATIVE || action == A_GET_REPLACE)
        notify_get(sh, err, sh->confirm_what); /* started; the result is notified later */
    else
        giii_shell_notify(sh, err, sh->confirm_what);
    if (err == 0 && (action == A_RESET_KEEP || action == A_RESET_ALL)) {
        sh->depth = 0;
        sh->scr = GIII_SCR_FIRST_RUN;
        sh->fr_step = 0;
        rebuild(sh);
        return;
    }
    sh->depth = 0;
    sh->scr = GIII_SCR_HOME;
    if (action == A_DELETE_SAVES || action == A_GET_NATIVE || action == A_GET_REPLACE ||
        action == A_NATIVE_ENABLE) {
        sh->scr = GIII_SCR_DETAIL;
        refresh_detail(sh);
    } else if (action == A_REMOVE_KEEP || action == A_REMOVE_ALL) {
        sh->scr = GIII_SCR_LIBRARY;
    } else if (action == A_SD_EXPORT) {
        sh->scr = GIII_SCR_USB;
    } else if (action == A_SD_FORMAT) {
        sh->scr = GIII_SCR_STORAGE;
    }
    sh->focus = 0;
    rebuild(sh);
}

static int clampv(int v)
{
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

static void activate(giii_shell_t *sh, giii_shell_row_t *r, int part)
{
    int err;
    sound(sh, GIII_UI_TAP);
    switch (r->action) {
    case A_OPEN:
        if (r->arg == GIII_SCR_KEYBOARD) {
            sh->kb_text[0] = '\0';
        }
        if (r->arg == GIII_SCR_PICKER) {
            sh->picking = true;
            sh->file_page = 0;
        }
        go(sh, (uint8_t)r->arg, 0);
        break;
    case A_LAUNCH: {
        const char *id = r->arg >= 10 ? sh->prefs.favorites[r->arg - 10] : sh->prefs.recent[r->arg];
        char copy[65];
        (void)snprintf(copy, sizeof(copy), "%s", id);
        launch(sh, copy);
        break;
    }
    case A_PKG:
        sh->detail = sh->pkgs[r->arg];
        sh->detail_catalog = sh->scr == GIII_SCR_CATALOG;
        if (!sh->detail_catalog) {
            sh->detail.installed = true; /* the library lists what is installed */
        }
        fetch_about(sh);
        go(sh, GIII_SCR_DETAIL, r->arg);
        break;
    case A_FR_LANG:
        sh->prefs.lang = (uint8_t)r->arg;
        changed(sh, "shell.language", "%s", r->arg == GIII_LANG_EN ? "en" : "ja");
        sh->fr_step++;
        rebuild(sh);
        break;
    case A_FR_NEXT:
        if (sh->fr_step >= 5) {
            sh->prefs.first_run_done = true;
            save_prefs(sh);
            sh->depth = 0;
            sh->scr = GIII_SCR_HOME;
        } else {
            sh->fr_step++;
        }
        rebuild(sh);
        break;
    case A_LANG:
        sh->prefs.lang = (uint8_t)r->arg;
        changed(sh, "shell.language", "%s", r->arg == GIII_LANG_EN ? "en" : "ja");
        save_prefs(sh);
        rebuild(sh);
        break;
    case A_TAB: {
        static const int f[] = {-1, GIII_SH_APP, GIII_SH_THEME, 99};
        sh->lib_filter = f[part & 3];
        rebuild(sh);
        break;
    }
    case A_WIFI_SCAN:
        sh->wifi_scan_error =
            sh->ops.wifi_scan != NULL ? sh->ops.wifi_scan(sh->ops.ctx) : GIII_ERR_UNSUPPORTED;
        sh->wifi_refreshed = sh->now;
        sh->wifi_show_results = sh->wifi_scan_error == GIII_OK;
        rebuild(sh);
        break;
    case A_WIFI_AP: {
        if (r->arg >= sh->nwifi || sh->ops.wifi_join == NULL)
            break;
        const giii_shell_wifi_ap_t *ap = &sh->wifi_aps[r->arg];
        (void)snprintf(sh->wifi_ssid, sizeof(sh->wifi_ssid), "%s", ap->ssid);
        if (ap->open) {
            err = sh->ops.wifi_join(sh->ops.ctx, sh->wifi_ssid, "");
            memset(sh->wifi_ssid, 0, sizeof(sh->wifi_ssid));
            if (err != GIII_OK)
                giii_shell_notify(sh, err, "network");
            rebuild(sh);
        } else {
            sh->kb_purpose = 2;
            memset(sh->kb_text, 0, sizeof(sh->kb_text));
            sh->kb_focus = 0;
            if (sh->ops.text_session != NULL)
                sh->ops.text_session(sh->ops.ctx, true, true);
            go(sh, GIII_SCR_KEYBOARD, 0);
        }
        break;
    }
    case A_WIFI_JOIN:
        if (sh->ops.text_session != NULL)
            sh->ops.text_session(sh->ops.ctx, true, false);
        sh->kb_purpose = 1;
        memset(sh->kb_text, 0, sizeof(sh->kb_text));
        memset(sh->wifi_ssid, 0, sizeof(sh->wifi_ssid));
        sh->kb_focus = 0;
        go(sh, GIII_SCR_KEYBOARD, 0);
        break;
    case A_HW_CHECK:
        (void)sh->ops.hardware_check(sh->ops.ctx, r->arg);
        rebuild(sh);
        break;
    case A_FILE_PAGE:
        sh->file_page = r->arg;
        sh->scroll = 0;
        sh->focus = 0;
        rebuild(sh);
        break;
    case A_FILE: {
        /* Grant exactly the displayed path, even if enumeration order changes. The OS
         * grant operation rechecks media availability and opens the selected file. */
        err = sh->ops.file_chosen != NULL
                  ? sh->ops.file_chosen(sh->ops.ctx, sh->picker_paths[r->arg])
                  : GIII_ERR_UNSUPPORTED;
        if (err == 0) {
            sh->picking = false;
            back(sh);
        } else {
            giii_shell_notify(sh, err, "sd");
        }
        break;
    }
    case A_SEARCH:
        if (sh->ops.text_session != NULL)
            sh->ops.text_session(sh->ops.ctx, true, false);
        sh->kb_purpose = 0;
        (void)snprintf(sh->kb_text, sizeof(sh->kb_text), "%s", sh->search);
        sh->kb_focus = 0;
        go(sh, GIII_SCR_KEYBOARD, 0);
        break;
    case A_GET:
        if (sh->detail.trust == GIII_TRUST_NATIVE && !sh->detail.installed) {
            confirm(sh, A_GET_NATIVE, sh->detail.name); /* Native Trust: its own consent */
            break;
        }
        err = sh->ops.get != NULL ? sh->ops.get(sh->ops.ctx, sh->detail.id) : GIII_ERR_UNSUPPORTED;
        notify_get(sh, err, sh->detail.name);
        if (err == 0) {
            sh->detail.update_available = false;
            refresh_detail(sh);
        }
        rebuild(sh);
        break;
    case A_REPLACE:
        confirm(sh, A_GET_REPLACE, sh->detail.name);
        break;
    case A_RUN:
        launch(sh, sh->detail.id);
        break;
    case A_APPLY:
    case A_REVERT: {
        const char *id = r->action == A_APPLY ? sh->detail.id : "";
        if (sh->detail.type == GIII_SH_THEME) {
            char copy[65];
            (void)snprintf(copy, sizeof(copy), "%s", id);
            theme_try(sh, copy);
            break;
        }
        err = sh->ops.apply_theme != NULL ? sh->ops.apply_theme(sh->ops.ctx, id) : 0;
        if (err != 0) {
            giii_shell_notify(sh, err, sh->detail.name);
        }
        rebuild(sh);
        break;
    }
    case A_THEME_KEEP:
        theme_end_trial(sh, true);
        break;
    case A_PLAN:
        sh->nplan = 0;
        sh->plan_trial = false;
        err = sh->ops.profile_plan(sh->ops.ctx, sh->detail.id, sh->plan, GIII_SH_PLAN_ROWS,
                                   &sh->nplan, &sh->plan_trial);
        if (err != 0) {
            giii_shell_notify(sh, err, sh->detail.name);
            rebuild(sh);
        } else {
            go(sh, GIII_SCR_PROFILE_PLAN, 0);
        }
        break;
    case A_PROFILE_ENABLE: {
        bool trial = false;
        err = sh->ops.profile_enable != NULL
                  ? sh->ops.profile_enable(sh->ops.ctx, sh->detail.id, &trial)
                  : GIII_ERR_UNSUPPORTED;
        back(sh); /* the plan is done with either way */
        if (err != 0) {
            giii_shell_notify(sh, err, sh->detail.name);
        } else if (trial) {
            sh->prof_trial = true;
            sh->prof_try_until = sh->now + GIII_THEME_TRY_US;
            go(sh, GIII_SCR_PROFILE_TRY, 0);
        } else {
            giii_shell_notify(sh, 0, sh->detail.name);
        }
        break;
    }
    case A_PROFILE_KEEP:
        profile_end_trial(sh, true);
        break;
    case A_PROFILE_UNDO:
        profile_end_trial(sh, false);
        break;
    case A_PROFILE_OFF: {
        char id[65];
        if (sh->ops.profile_active != NULL && sh->ops.profile_active(sh->ops.ctx, r->arg, id) &&
            sh->ops.profile_disable != NULL) {
            err = sh->ops.profile_disable(sh->ops.ctx, id);
            if (err != 0) {
                giii_shell_notify(sh, err, id);
            }
        }
        rebuild(sh);
        break;
    }
    case A_SETTINGS_UNDO:
        err = sh->ops.settings_undo != NULL ? sh->ops.settings_undo(sh->ops.ctx)
                                            : GIII_ERR_UNSUPPORTED;
        if (err != 0) {
            giii_shell_notify(sh, err, tr(sh, S_UNDO_LAST));
        } else {
            note(sh, 0, 0, "%s", tr(sh, S_PROFILE_REVERTED));
        }
        rebuild(sh);
        break;
    case A_THEME_UNDO:
        theme_end_trial(sh, false);
        break;
    case A_THEMES:
        sh->lib_filter = GIII_SH_THEME;
        go(sh, GIII_SCR_LIBRARY, 0);
        break;
    case A_THEME_PREV: {
        char prev[65];
        (void)snprintf(prev, sizeof(prev), "%s", sh->prefs.theme_prev);
        find_pkg_name(sh, prev, sh->detail.name, sizeof(sh->detail.name));
        theme_try(sh, prev);
        break;
    }
    case A_FAV: {
        bool fav = is_favorite(sh, sh->detail.id);
        for (int i = 0; i < 6; i++) {
            if (fav && strcmp(sh->prefs.favorites[i], sh->detail.id) == 0) {
                sh->prefs.favorites[i][0] = '\0';
            } else if (!fav && sh->prefs.favorites[i][0] == '\0') {
                (void)snprintf(sh->prefs.favorites[i], sizeof(sh->prefs.favorites[i]), "%s",
                               sh->detail.id);
                break;
            }
        }
        save_prefs(sh);
        rebuild(sh);
        break;
    }
    case A_REMOVE_KEEP:
    case A_REMOVE_ALL:
    case A_DELETE_SAVES:
    case A_RESET_KEEP:
    case A_RESET_ALL:
    case A_SD_EXPORT:
    case A_SD_FORMAT:
    case A_NATIVE_ENABLE:
        confirm(sh, r->action, r->title);
        break;
    case A_CONFIRM_NEXT:
        if (sh->now - sh->confirm_t >= 600000) {
            sh->confirm_step = 1;
            sh->confirm_t = sh->now;
            sh->focus = 0;
            rebuild(sh);
        }
        break;
    case A_CONFIRM_DO:
        if (sh->confirm_step == 1 && sh->now - sh->confirm_t >= 600000) {
            destructive(sh, sh->confirm_action);
        }
        break;
    case A_CANCEL:
        back(sh);
        break;
    case A_EXT_TOGGLE:
        err = sh->ops.ext_toggle != NULL ? sh->ops.ext_toggle(sh->ops.ctx, r->arg)
                                         : GIII_ERR_UNSUPPORTED;
        if (err != 0) {
            giii_shell_notify(sh, err, r->title);
        }
        rebuild(sh);
        break;
    case A_WIDGET_UP:
        err = sh->ops.widget_up != NULL ? sh->ops.widget_up(sh->ops.ctx, r->arg)
                                        : GIII_ERR_UNSUPPORTED;
        if (err != 0)
            giii_shell_notify(sh, err, r->title);
        rebuild(sh);
        break;
    case A_EXT_OPEN:
        err =
            sh->ops.ext_open != NULL ? sh->ops.ext_open(sh->ops.ctx, r->arg) : GIII_ERR_UNSUPPORTED;
        if (err != 0) {
            giii_shell_notify(sh, err, r->title);
            rebuild(sh);
        }
        break;
    case A_EXT_TRY:
        err = sh->ops.launcher_try != NULL ? sh->ops.launcher_try(sh->ops.ctx, r->arg)
                                           : GIII_ERR_UNSUPPORTED;
        if (err != 0) {
            giii_shell_notify(sh, err, r->title);
            rebuild(sh);
        } else {
            /* Home is now the one on trial; HOME brings the keep / undo screen */
            sh->launcher_trial = true;
            sh->launcher_until = sh->now + GIII_THEME_TRY_US;
            sh->depth = 0;
            sh->scr = GIII_SCR_HOME;
            sh->focus = 0;
            sh->scroll = 0;
            rebuild(sh);
        }
        break;
    case A_LAUNCHER_OFF:
        if (sh->ops.launcher_end != NULL) {
            (void)sh->ops.launcher_end(sh->ops.ctx, false);
        }
        sh->launcher_trial = false;
        note(sh, 0, 0, "%s", tr(sh, S_LAUNCHER_REVERTED));
        rebuild(sh);
        break;
    case A_LAUNCHER_KEEP:
    case A_LAUNCHER_UNDO:
        launcher_end_trial(sh, r->action == A_LAUNCHER_KEEP);
        sh->depth = 0;
        sh->scr = GIII_SCR_HOME;
        sh->focus = 0;
        sh->scroll = 0;
        rebuild(sh);
        break;
    case A_CHOOSE: {
        bool always = sh->choose_always;
        sh->choosing = false;
        back(sh);
        if (sh->ops.chosen != NULL) {
            sh->ops.chosen(sh->ops.ctx, (int)r->arg, always);
        }
        break;
    }
    case A_CHOOSE_ALWAYS:
        sh->choose_always = !sh->choose_always;
        rebuild(sh);
        break;
    case A_WIDGET:
        break; /* taps go to the widget itself (tap()) */
    case A_BRIGHT:
    case A_VOLUME: {
        uint8_t *v = r->action == A_BRIGHT ? &sh->prefs.brightness : &sh->prefs.volume;
        int d = part == 1 ? -10 : part == 2 ? 10 : 0;
        *v = (uint8_t)clampv(*v + d);
        if (r->action == A_BRIGHT && sh->ops.set_brightness != NULL) {
            sh->ops.set_brightness(sh->ops.ctx, *v < 10 ? 10 : *v); /* never fully dark */
        } else if (r->action == A_VOLUME && sh->ops.set_volume != NULL) {
            sh->ops.set_volume(sh->ops.ctx, sh->prefs.muted ? 0 : *v);
        }
        changed(sh, r->action == A_BRIGHT ? "display.brightness" : "sound.volume", "%u",
                *v < 5 && r->action == A_BRIGHT ? 5u : *v);
        save_prefs(sh);
        rebuild(sh);
        break;
    }
    case A_MUTE:
        sh->prefs.muted = !sh->prefs.muted;
        if (sh->ops.set_volume != NULL) {
            sh->ops.set_volume(sh->ops.ctx, sh->prefs.muted ? 0 : sh->prefs.volume);
        }
        changed(sh, "sound.muted", "%s", tf(sh->prefs.muted));
        save_prefs(sh);
        rebuild(sh);
        break;
    case A_AIRPLANE:
        if (sh->ops.set_airplane != NULL) {
            sh->ops.set_airplane(sh->ops.ctx, !sh->st.airplane);
        }
        changed(sh, "net.airplane", "%s", tf(!sh->st.airplane));
        rebuild(sh);
        break;
    case A_BIG:
        sh->prefs.scale = sh->prefs.scale == 2 ? 1 : 2;
        sh->scroll = 0;
        changed(sh, "display.large_text", "%s", tf(sh->prefs.scale == 2));
        save_prefs(sh);
        rebuild(sh);
        break;
    case A_CONTRAST:
        sh->prefs.high_contrast = !sh->prefs.high_contrast;
        changed(sh, "display.high_contrast", "%s", tf(sh->prefs.high_contrast));
        save_prefs(sh);
        rebuild(sh);
        break;
    case A_MOTION:
        sh->prefs.reduced_motion = !sh->prefs.reduced_motion;
        changed(sh, "display.reduced_motion", "%s", tf(sh->prefs.reduced_motion));
        save_prefs(sh);
        rebuild(sh);
        break;
    case A_LEFT:
        sh->prefs.left_handed = !sh->prefs.left_handed;
        changed(sh, "input.left_handed", "%s", tf(sh->prefs.left_handed));
        save_prefs(sh);
        rebuild(sh);
        break;
    case A_CONTROLLER:
        sh->prefs.controller_only = !sh->prefs.controller_only;
        changed(sh, "input.controller_only", "%s", tf(sh->prefs.controller_only));
        save_prefs(sh);
        rebuild(sh);
        break;
    case A_USB_DRIVE:
        err = sh->ops.usb_drive != NULL ? sh->ops.usb_drive(sh->ops.ctx, !sh->st.usb_exposed)
                                        : GIII_ERR_UNSUPPORTED;
        if (err != 0) {
            giii_shell_notify(sh, err, tr(sh, S_USB_DRIVE));
        }
        rebuild(sh);
        break;
    case A_SD_EXPORT_STOP:
        err =
            sh->ops.sd_drive != NULL ? sh->ops.sd_drive(sh->ops.ctx, false) : GIII_ERR_UNSUPPORTED;
        if (err != GIII_OK)
            giii_shell_notify(sh, err, tr(sh, S_SD_EXPORT_STOP));
        rebuild(sh);
        break;
    case A_USB_MODE:
        err = sh->ops.usb_mode != NULL ? sh->ops.usb_mode(sh->ops.ctx, (uint8_t)r->arg)
                                       : GIII_ERR_UNSUPPORTED;
        if (err != 0) {
            giii_shell_notify(sh, err, r->title);
        }
        rebuild(sh);
        break;
    case A_APP_PERMS:
        if (sh->ops.app_perms != NULL && sh->ops.app_perms(sh->ops.ctx, r->arg, &sh->perms_app)) {
            go(sh, GIII_SCR_APP_PERMS, r->arg);
        }
        break;
    case A_REVOKE:
        if (sh->ops.revoke != NULL && sh->ops.revoke(sh->ops.ctx, sh->perms_app.app, r->arg) == 0) {
            sh->perms_app.perms &= ~r->arg;
        }
        rebuild(sh);
        break;
    case A_STOP_APP:
        if (sh->ops.stop_app != NULL) {
            (void)sh->ops.stop_app(sh->ops.ctx, r->title);
        }
        rebuild(sh);
        break;
    case A_EXPORT:
        err = sh->ops.export_diagnostics != NULL ? sh->ops.export_diagnostics(sh->ops.ctx)
                                                 : GIII_ERR_UNSUPPORTED;
        giii_shell_notify(sh, err, tr(sh, S_DIAG));
        rebuild(sh);
        break;
    case A_RECOVERY_BOOT:
        if (sh->ops.reboot_recovery != NULL) {
            sh->ops.reboot_recovery(sh->ops.ctx);
        }
        break;
    case A_NOTE: {
        int action = sh->notes[r->arg].action;
        memmove(&sh->notes[r->arg], &sh->notes[r->arg + 1],
                sizeof(sh->notes[0]) * (sh->nnotes - r->arg - 1));
        sh->nnotes--;
        if (action > 0) {
            go(sh, (uint8_t)action, 0);
        } else {
            rebuild(sh);
        }
        break;
    }
    default:
        break;
    }
}

/* --- keyboard ------------------------------------------------------------------------------- */

/* Three layouts on four rows between the title row (the text field) and the nav bar:
 *   0 letters: the whole QWERTY at once, shift, 123/kana(or show)/space/OK
 *   1 kana:    the phone 12-key; tapping a key again within a second steps through its row
 *   2 symbols: digits and every printable ASCII mark over two pages (#+=) */
enum {
    KB_CHAR,
    KB_SWITCH, /* letters -> symbols -> letters; kana -> letters */
    KB_KANA,
    KB_REVEAL,
    KB_SPACE,
    KB_DEL,
    KB_OK,
    KB_SHIFT,
    KB_SYMPAGE,
    KB_CYCLE, /* kana key: arg is the row in k_kana */
    KB_MARK,  /* ゛゜小 on the last character */
};

typedef struct {
    giii_rect_t r;
    uint8_t code;
    uint8_t arg;
    char label[12];
} kb_key_t;

#define KB_MAX_KEYS 40

static const char *const k_kana[11] = {
    "あいうえおぁぃぅぇぉ", "かきくけこ", "さしすせそ", "たちつてとっ",
    "なにぬねの",           "はひふへほ", "まみむめも", "やゆよゃゅょ",
    "らりるれろ",           "わをんゎー", "、。？！",
};

static const char *const k_marks[] = {
    "かが", "きぎ", "くぐ",   "けげ", "こご", "さざ",   "しじ",   "すず",   "せぜ",   "そぞ",
    "ただ", "ちぢ", "つっづ", "てで", "とど", "はばぱ", "ひびぴ", "ふぶぷ", "へべぺ", "ほぼぽ",
    "あぁ", "いぃ", "うぅゔ", "えぇ", "おぉ", "やゃ",   "ゆゅ",   "よょ",   "わゎ",
};

/* The n-th UTF-8 character of s into out; false past the end. */
static bool utf8_nth(const char *s, int n, char *out, size_t cap)
{
    const char *p = s, *end = s + strlen(s);
    for (int i = 0; p < end; i++) {
        const char *q = p;
        (void)giii_utf8_next(&p, end);
        if (i == n) {
            (void)snprintf(out, cap, "%.*s", (int)(p - q), q);
            return true;
        }
    }
    return false;
}

static int utf8_count(const char *s)
{
    int n = 0;
    const char *p = s, *end = s + strlen(s);
    while (p < end) {
        (void)giii_utf8_next(&p, end);
        n++;
    }
    return n;
}

static int16_t kb_row_h(const giii_shell_t *sh)
{
    return (int16_t)((content_bottom(sh) - content_top(sh)) / 4);
}

static void kb_put(const giii_shell_t *sh, kb_key_t *k, int *n, int row, int x0, int x1,
                   uint8_t code, uint8_t arg, const char *label)
{
    if (*n >= KB_MAX_KEYS)
        return;
    int16_t h = kb_row_h(sh);
    k[*n] = (kb_key_t){
        {(int16_t)x0, (int16_t)(content_top(sh) + row * h), (int16_t)(x1 - x0), h}, code, arg, ""};
    (void)snprintf(k[*n].label, sizeof(k[*n].label), "%s", label);
    (*n)++;
}

/* One character per key, spread evenly over [x0, x1). */
static void kb_chars_row(const giii_shell_t *sh, kb_key_t *k, int *n, int row, int x0, int x1,
                         const char *chars)
{
    int count = utf8_count(chars);
    for (int i = 0; i < count; i++) {
        char c[8];
        (void)utf8_nth(chars, i, c, sizeof(c));
        kb_put(sh, k, n, row, x0 + i * (x1 - x0) / count, x0 + (i + 1) * (x1 - x0) / count, KB_CHAR,
               0, c);
    }
}

static int kb_keys(const giii_shell_t *sh, kb_key_t *k)
{
    int n = 0, w = lw(sh), unit = w / 10, edge = w * 3 / 20;
    const char *second = sh->kb_purpose == 2
                             ? tr(sh, sh->secret_reveal ? S_HIDE_PASSWORD : S_SHOW_PASSWORD)
                             : tr(sh, S_KB_KANA);
    uint8_t second_code = sh->kb_purpose == 2 ? KB_REVEAL : KB_KANA;
    if (sh->kb_layout == 1) {
        static const int grid[4][4] = {{0, 1, 2, -KB_DEL},
                                       {3, 4, 5, -KB_SPACE},
                                       {6, 7, 8, -KB_OK},
                                       {-KB_SWITCH, -KB_MARK, 9, 10}};
        for (int row = 0; row < 4; row++) {
            for (int col = 0; col < 4; col++) {
                int g = grid[row][col], x0 = col * w / 4, x1 = (col + 1) * w / 4;
                char first[8];
                if (g >= 0) {
                    (void)utf8_nth(k_kana[g], 0, first, sizeof(first));
                    if (g == 10)
                        (void)snprintf(first, sizeof(first), "、。");
                    kb_put(sh, k, &n, row, x0, x1, KB_CYCLE, (uint8_t)g, first);
                } else {
                    uint8_t code = (uint8_t)-g;
                    kb_put(sh, k, &n, row, x0, x1, code, 0,
                           code == KB_DEL     ? tr(sh, S_KB_DEL)
                           : code == KB_SPACE ? tr(sh, S_KB_SPACE)
                           : code == KB_OK    ? tr(sh, S_OK)
                           : code == KB_MARK  ? "゛゜小"
                                              : tr(sh, S_KB_ABC));
                }
            }
        }
        return n;
    }
    if (sh->kb_layout == 2) {
        bool more = sh->kb_page != 0;
        kb_chars_row(sh, k, &n, 0, 0, w, more ? "[]{}#%^*+=" : "1234567890");
        if (more)
            kb_chars_row(sh, k, &n, 1, (w - 7 * unit) / 2, (w + 7 * unit) / 2, "_\\|~<>`");
        else
            kb_chars_row(sh, k, &n, 1, 0, w, "-/:;()$&@\"");
        kb_put(sh, k, &n, 2, 0, edge, KB_SYMPAGE, 0, more ? "123" : "#+=");
        kb_chars_row(sh, k, &n, 2, edge, w - edge, ".,?!'");
    } else {
        bool shift = sh->kb_page != 0;
        kb_chars_row(sh, k, &n, 0, 0, w, shift ? "QWERTYUIOP" : "qwertyuiop");
        kb_chars_row(sh, k, &n, 1, unit / 2, w - unit / 2, shift ? "ASDFGHJKL" : "asdfghjkl");
        kb_put(sh, k, &n, 2, 0, edge, KB_SHIFT, 0, "↑");
        kb_chars_row(sh, k, &n, 2, edge, w - edge, shift ? "ZXCVBNM" : "zxcvbnm");
    }
    kb_put(sh, k, &n, 2, w - edge, w, KB_DEL, 0, tr(sh, S_KB_DEL));
    kb_put(sh, k, &n, 3, 0, w / 5, KB_SWITCH, 0, tr(sh, sh->kb_layout == 2 ? S_KB_ABC : S_KB_NUM));
    kb_put(sh, k, &n, 3, w / 5, w * 2 / 5, second_code, 0, second);
    kb_put(sh, k, &n, 3, w * 2 / 5, w * 4 / 5, KB_SPACE, 0, tr(sh, S_KB_SPACE));
    kb_put(sh, k, &n, 3, w * 4 / 5, w, KB_OK, 0, tr(sh, S_OK));
    return n;
}

static bool kb_append(giii_shell_t *sh, const char *s)
{
    size_t n = strlen(sh->kb_text);
    size_t limit = sh->kb_purpose == 1 ? 33 : sh->kb_purpose == 2 ? 65 : 32;
    if (n + strlen(s) >= limit)
        return false;
    memcpy(sh->kb_text + n, s, strlen(s) + 1);
    if (sh->kb_purpose == 2 && s[0] != '\0')
        sh->secret_until = sh->now + 1000000;
    return true;
}

/* Byte offset of the last UTF-8 character of the text. */
static size_t kb_last(const giii_shell_t *sh)
{
    size_t n = strlen(sh->kb_text);
    while (n > 0) {
        n--;
        if (((unsigned char)sh->kb_text[n] & 0xC0) != 0x80)
            break;
    }
    return n;
}

static void kb_delete(giii_shell_t *sh)
{
    sh->secret_until = 0;
    sh->secret_reveal = false;
    sh->kb_text[kb_last(sh)] = '\0';
}

/* The kana key again within a second: replace the character just typed with the next one. */
static void kb_cycle(giii_shell_t *sh, uint8_t row)
{
    const char *keys = k_kana[row];
    char c[8] = "";
    if (sh->kb_cycle == row + 1 && sh->now < sh->kb_cycle_until) {
        sh->kb_text[kb_last(sh)] = '\0';
        sh->kb_cycle_index = (uint8_t)((sh->kb_cycle_index + 1) % utf8_count(keys));
        (void)utf8_nth(keys, sh->kb_cycle_index, c, sizeof(c));
        (void)kb_append(sh, c);
    } else {
        sh->kb_cycle_index = 0;
        (void)utf8_nth(keys, 0, c, sizeof(c));
        if (!kb_append(sh, c))
            return; /* full: nothing to step through */
    }
    sh->kb_cycle = (uint8_t)(row + 1);
    sh->kb_cycle_until = sh->now + 1000000;
}

/* ゛゜小: か→が, は→ば→ぱ, つ→っ→づ, あ→ぁ … and back. */
static void kb_mark(giii_shell_t *sh)
{
    size_t at = kb_last(sh);
    const char *last = sh->kb_text + at;
    if (*last == '\0')
        return;
    for (size_t g = 0; g < sizeof(k_marks) / sizeof(k_marks[0]); g++) {
        int count = utf8_count(k_marks[g]);
        for (int i = 0; i < count; i++) {
            char c[8] = "";
            (void)utf8_nth(k_marks[g], i, c, sizeof(c));
            if (strcmp(c, last) == 0) {
                (void)utf8_nth(k_marks[g], (i + 1) % count, c, sizeof(c));
                sh->kb_text[at] = '\0';
                (void)kb_append(sh, c);
                return;
            }
        }
    }
}

static void kb_press(giii_shell_t *sh, uint8_t code, uint8_t arg, const char *text)
{
    if (code != KB_CYCLE)
        sh->kb_cycle = 0;
    if (code == KB_SWITCH || code == KB_KANA) {
        sh->secret_until = 0;
        sh->secret_reveal = false;
        sh->kb_layout = code == KB_KANA ? 1 : sh->kb_layout == 0 ? 2 : 0;
        sh->kb_page = 0;
        sh->kb_focus = 0;
    } else if (code == KB_REVEAL) {
        sh->secret_reveal = !sh->secret_reveal;
        sh->secret_until = 0;
    } else if (code == KB_SHIFT || code == KB_SYMPAGE) {
        sh->kb_page = (uint8_t)!sh->kb_page;
    } else if (code == KB_CYCLE) {
        kb_cycle(sh, arg);
    } else if (code == KB_MARK) {
        kb_mark(sh);
    } else if (code == KB_SPACE) {
        (void)kb_append(sh, " ");
    } else if (code == KB_DEL) {
        kb_delete(sh);
    } else if (code == KB_OK) {
        sh->secret_until = 0;
        sh->secret_reveal = false;
        if (sh->kb_purpose == 1) {
            if (sh->kb_text[0] == '\0' || strlen(sh->kb_text) > 32)
                return;
            memcpy(sh->wifi_ssid, sh->kb_text, strlen(sh->kb_text) + 1);
            memset(sh->kb_text, 0, sizeof(sh->kb_text));
            sh->kb_purpose = 2;
            if (sh->kb_layout == 1)
                sh->kb_layout = 0; /* a password has no kana key */
            if (sh->ops.text_session != NULL)
                sh->ops.text_session(sh->ops.ctx, true, true);
            sh->kb_focus = 0;
            rebuild(sh);
            return;
        }
        if (sh->kb_purpose == 2) {
            int err = sh->ops.wifi_join(sh->ops.ctx, sh->wifi_ssid, sh->kb_text);
            memset(sh->kb_text, 0, sizeof(sh->kb_text));
            memset(sh->wifi_ssid, 0, sizeof(sh->wifi_ssid));
            sh->kb_purpose = 0;
            giii_shell_notify(sh, err, err == GIII_OK ? tr(sh, S_WIFI) : "network");
        } else {
            (void)snprintf(sh->search, sizeof(sh->search), "%.31s", sh->kb_text);
        }
        back(sh);
        return;
    } else if (text != NULL) {
        (void)kb_append(sh, text);
        if (sh->kb_layout == 0)
            sh->kb_page = 0; /* shift is for one letter */
    }
    sh->dirty = true;
}

static void kb_activate(giii_shell_t *sh, int index)
{
    kb_key_t keys[KB_MAX_KEYS];
    int n = kb_keys(sh, keys);
    if (index >= 0 && index < n)
        kb_press(sh, keys[index].code, keys[index].arg, keys[index].label);
}

static bool kb_hit(giii_shell_t *sh, int16_t x, int16_t y)
{
    kb_key_t keys[KB_MAX_KEYS];
    int n = kb_keys(sh, keys);
    for (int i = 0; i < n; i++) {
        giii_rect_t c = keys[i].r;
        if (x >= c.x && x < c.x + c.w && y >= c.y && y < c.y + c.h) {
            sh->kb_focus = (uint8_t)i;
            kb_activate(sh, i);
            return true;
        }
    }
    return false;
}

/* Controller: left/right step through the keys, up/down go to the key above/below. */
static void kb_move(giii_shell_t *sh, int dx, int dy)
{
    kb_key_t keys[KB_MAX_KEYS];
    int n = kb_keys(sh, keys);
    int cur = sh->kb_focus < n ? sh->kb_focus : 0;
    if (dy == 0) {
        sh->kb_focus = (uint8_t)((cur + n + dx) % n);
    } else {
        int16_t h = keys[cur].r.h, cx = (int16_t)(keys[cur].r.x + keys[cur].r.w / 2);
        int16_t ty = (int16_t)(keys[cur].r.y + dy * h);
        if (ty < content_top(sh))
            ty = (int16_t)(ty + 4 * h);
        else if (ty >= content_top(sh) + 4 * h)
            ty = (int16_t)(ty - 4 * h);
        int best = cur, dist = 1 << 30;
        for (int i = 0; i < n; i++) {
            int d = abs(keys[i].r.x + keys[i].r.w / 2 - cx);
            if (keys[i].r.y == ty && d < dist) {
                dist = d;
                best = i;
            }
        }
        sh->kb_focus = (uint8_t)best;
    }
    sh->dirty = true;
}

/* --- rendering -------------------------------------------------------------------------------- */

static bool text_fits(const giii_font_t *font, giii_rect_t box, bool wrap, const char *s)
{
    if (!s[0])
        return true;
    int h = wrap ? giii_text_height(font, box.w, 2, s, strlen(s)) - 2 : font->height;
    return h <= box.h && (wrap || giii_text_width(font, s, strlen(s)) <= box.w);
}

static void text(giii_shell_t *sh, giii_canvas_t *c, giii_rect_t box, uint16_t color, bool wrap,
                 const char *s)
{
    char fitted[512];
    if (!text_fits(sh->rf, box, wrap, s)) {
        fitted[0] = '\0';
        const char *p = s, *end = s + strlen(s);
        size_t kept = 0;
        while (p < end) {
            (void)giii_utf8_next(&p, end);
            size_t n = (size_t)(p - s);
            if (n + sizeof("…") > sizeof(fitted))
                break;
            memcpy(fitted, s, n);
            memcpy(fitted + n, "…", sizeof("…"));
            if (!text_fits(sh->rf, box, wrap, fitted))
                break;
            kept = n;
        }
        memcpy(fitted, s, kept);
        memcpy(fitted + kept, "…", sizeof("…"));
        if (!text_fits(sh->rf, box, wrap, fitted)) {
            sh->metrics.text_violations++;
            fitted[0] = '\0';
        }
        s = fitted;
    }
    const giii_rect_t *parent = &sh->text_parent;
    if (box.w <= 0 || box.h <= 0 || box.x < parent->x || box.y < parent->y ||
        box.x + box.w > parent->x + parent->w || box.y + box.h > parent->y + parent->h)
        sh->metrics.text_violations++;
    giii_text_style_t st = {.font = sh->rf, .color = color, .wrap = wrap, .line_gap = 2};
    giii_draw_text(c, box, &st, s, strlen(s));
}

/* --- the built-in look: shapes and glyphs ------------------------------------------------- */

/* The radius that fits b. */
static int fit_radius(giii_rect_t b, int rad)
{
    if (rad > b.h / 2) {
        rad = b.h / 2;
    }
    if (rad > b.w / 2) {
        rad = b.w / 2;
    }
    return rad;
}

/* How far row yy of a rounded rectangle h high starts in from its sides. */
static int round_inset(int rad, int h, int yy)
{
    int dy = yy < rad ? rad - yy : yy >= h - rad ? yy - (h - rad - 1) : 0;
    if (dy <= 0) {
        return 0;
    }
    int dx = 0; /* the circle's half width at dy */
    while ((dx + 1) * (dx + 1) + dy * dy <= rad * rad) {
        dx++;
    }
    return rad - dx;
}

/* A filled rectangle with rounded corners (radius 0: square). */
static void fill_round(giii_canvas_t *c, giii_rect_t b, int rad, uint16_t color)
{
    rad = fit_radius(b, rad);
    for (int yy = 0; yy < b.h; yy++) {
        int inset = round_inset(rad, b.h, yy);
        giii_fill_rect(c,
                       (giii_rect_t){(int16_t)(b.x + inset), (int16_t)(b.y + yy),
                                     (int16_t)(b.w - 2 * inset), 1},
                       color);
    }
}

static void fill_circle(giii_canvas_t *c, int cx, int cy, int r, uint16_t color)
{
    fill_round(
        c, (giii_rect_t){(int16_t)(cx - r), (int16_t)(cy - r), (int16_t)(2 * r), (int16_t)(2 * r)},
        r, color);
}

/* A rounded rectangle with a `t` px border of `edge` around `inside`. */
static void ring_round(giii_canvas_t *c, giii_rect_t b, int rad, int t, uint16_t edge,
                       uint16_t inside)
{
    fill_round(c, b, rad, edge);
    fill_round(c,
               (giii_rect_t){(int16_t)(b.x + t), (int16_t)(b.y + t), (int16_t)(b.w - 2 * t),
                             (int16_t)(b.h - 2 * t)},
               rad > t ? rad - t : 0, inside);
}

/* A 2 px line: glyphs read at arm's length on a 2" screen. */
static void stroke(giii_canvas_t *c, int x0, int y0, int x1, int y1, uint16_t color)
{
    giii_draw_line(c, x0, y0, x1, y1, color);
    giii_draw_line(c, x0 + 1, y0, x1 + 1, y1, color);
    giii_draw_line(c, x0, y0 + 1, x1, y1 + 1, color);
}

enum { G_BACK, G_HOME, G_LIBRARY, G_STORE, G_BELL, G_QUICK, G_GEAR, G_MINUS, G_PLUS };

/* Line glyphs in a 20x20 box at (x, y); `bg` is what is under them (for cut-outs). */
static void glyph(giii_canvas_t *c, int g, int x, int y, uint16_t col, uint16_t bg)
{
    switch (g) {
    case G_BACK:
        stroke(c, x + 13, y + 3, x + 6, y + 10, col);
        stroke(c, x + 6, y + 10, x + 13, y + 17, col);
        break;
    case G_HOME:
        stroke(c, x + 2, y + 10, x + 10, y + 2, col);
        stroke(c, x + 10, y + 2, x + 18, y + 10, col);
        stroke(c, x + 4, y + 9, x + 4, y + 17, col);
        stroke(c, x + 16, y + 9, x + 16, y + 17, col);
        stroke(c, x + 4, y + 17, x + 16, y + 17, col);
        break;
    case G_LIBRARY:
        for (int i = 0; i < 4; i++)
            fill_round(
                c,
                (giii_rect_t){(int16_t)(x + 2 + (i % 2) * 9), (int16_t)(y + 2 + (i / 2) * 9), 7, 7},
                2, col);
        break;
    case G_STORE:
        fill_round(c, (giii_rect_t){(int16_t)(x + 3), (int16_t)(y + 7), 14, 11}, 2, col);
        stroke(c, x + 7, y + 7, x + 7, y + 3, col);
        stroke(c, x + 7, y + 3, x + 12, y + 3, col);
        stroke(c, x + 12, y + 3, x + 12, y + 7, col);
        break;
    case G_BELL:
        fill_round(c, (giii_rect_t){(int16_t)(x + 5), (int16_t)(y + 3), 10, 12}, 5, col);
        giii_fill_rect(c, (giii_rect_t){(int16_t)(x + 3), (int16_t)(y + 12), 14, 3}, col);
        fill_circle(c, x + 10, y + 17, 2, col);
        break;
    case G_QUICK:
        for (int i = 0; i < 3; i++) {
            int yy = y + 4 + i * 6, kx = x + (i == 1 ? 13 : 6);
            giii_fill_rect(c, (giii_rect_t){(int16_t)(x + 2), (int16_t)yy, 16, 2}, col);
            fill_circle(c, kx, yy + 1, 3, col);
        }
        break;
    case G_GEAR:
        for (int i = 0; i < 4; i++) {
            giii_fill_rect(
                c, (giii_rect_t){(int16_t)(x + 8), (int16_t)(y + (i % 2 ? 0 : 15)), 4, 5}, col);
            giii_fill_rect(
                c, (giii_rect_t){(int16_t)(x + (i % 2 ? 0 : 15)), (int16_t)(y + 8), 5, 4}, col);
        }
        fill_circle(c, x + 10, y + 10, 7, col);
        fill_circle(c, x + 10, y + 10, 3, bg);
        break;
    case G_MINUS:
        giii_fill_rect(c, (giii_rect_t){(int16_t)(x + 3), (int16_t)(y + 9), 14, 3}, col);
        break;
    case G_PLUS:
        giii_fill_rect(c, (giii_rect_t){(int16_t)(x + 3), (int16_t)(y + 9), 14, 3}, col);
        giii_fill_rect(c, (giii_rect_t){(int16_t)(x + 9), (int16_t)(y + 3), 3, 14}, col);
        break;
    default:
        break;
    }
}

/* A package's tile colour: muted, picked from its id so it stays the same everywhere. */
static uint16_t art_color(const char *id)
{
    const uint16_t k[6] = {giii_rgb(27, 35, 64), giii_rgb(42, 59, 47), giii_rgb(58, 42, 62),
                           giii_rgb(59, 51, 36), giii_rgb(31, 58, 60), giii_rgb(62, 38, 38)};
    uint32_t h = 2166136261u;
    for (; *id; id++) {
        h = (h ^ (uint8_t)*id) * 16777619u;
    }
    return k[h % 6];
}

/* An image centred in b, shrunk (nearest pixel) when larger, cut to b's rounded corners.
 * Magenta (0xF81F) is transparent. */
static void draw_image_fit(giii_canvas_t *c, const giii_shell_image_t *im, giii_rect_t b, int rad)
{
    int side = im->w > im->h ? im->w : im->h, box = b.w < b.h ? b.w : b.h;
    int dw = im->w, dh = im->h;
    if (side > box) {
        dw = im->w * box / side;
        dh = im->h * box / side;
    }
    if (dw < 1 || dh < 1) {
        return;
    }
    rad = fit_radius(b, rad);
    int x0 = b.x + (b.w - dw) / 2, y0 = b.y + (b.h - dh) / 2;
    int cx0 = c->clip.x, cx1 = c->clip.x + c->clip.w;
    for (int yy = 0; yy < dh; yy++) {
        int y = y0 + yy;
        if (y < c->clip.y || y >= c->clip.y + c->clip.h) {
            continue;
        }
        int inset = round_inset(rad, b.h, y - b.y);
        int lo = b.x + inset > cx0 ? b.x + inset : cx0;
        int hi = b.x + b.w - inset < cx1 ? b.x + b.w - inset : cx1;
        const uint16_t *src = im->px + (size_t)(yy * im->h / dh) * (size_t)im->w;
        uint16_t *dst = c->px + (size_t)y * (size_t)c->stride;
        for (int xx = 0; xx < dw; xx++) {
            int x = x0 + xx;
            uint16_t v = src[xx * im->w / dw];
            if (x >= lo && x < hi && v != 0xF81F) {
                dst[x] = v;
            }
        }
    }
}

/* The package's own Home tile image (its manifest "icon"), if it has one. */
static bool pkg_image(const giii_shell_t *sh, const char *id, giii_shell_image_t *out)
{
    *out = (giii_shell_image_t){0};
    return id[0] && sh->ops.pkg_icon != NULL && sh->ops.pkg_icon(sh->ops.ctx, id, out) &&
           out->px != NULL && out->w > 0 && out->h > 0;
}

/* Buttons and tracks one step up from a card; still visible in high contrast. */
static uint16_t raised(const giii_shell_t *sh)
{
    return sh->prefs.high_contrast ? giii_rgb(96, 96, 96) : C_RAISED;
}

static int radius(const giii_shell_t *sh, const giii_shell_row_t *r)
{
    return themed(sh) && !system_screen(sh) && !r->sys ? sh->style.radius : 10;
}

/* The first character of `name`, large and centred in b (the built-in "icon"). */
static void art_letter(giii_shell_t *sh, giii_canvas_t *c, giii_rect_t b, const char *name,
                       uint16_t color)
{
    char letter[5] = "";
    const char *q = name;
    uint32_t cp = giii_utf8_next(&q, name + strlen(name));
    size_t n = (size_t)(q - name);
    if (cp != 0 && n < sizeof(letter)) {
        memcpy(letter, name, n);
        letter[n] = '\0';
    }
    const giii_font_t *keep = sh->rf;
    giii_rect_t parent = sh->text_parent;
    sh->rf = giii_font_builtin_large();
    sh->text_parent = b;
    int tw = giii_text_width(sh->rf, letter, strlen(letter));
    if (tw > 0 && tw <= b.w && sh->rf->height <= b.h)
        text(sh, c,
             (giii_rect_t){(int16_t)(b.x + (b.w - tw) / 2),
                           (int16_t)(b.y + (b.h - sh->rf->height) / 2), (int16_t)tw,
                           sh->rf->height},
             color, false, letter);
    sh->rf = keep;
    sh->text_parent = parent;
}

/* --- bars ------------------------------------------------------------------------------------ */

static void draw_status(giii_shell_t *sh, giii_canvas_t *c)
{
    sh->text_parent = (giii_rect_t){0, 0, lw(sh), STATUS_H};
    pal_t p = system_palette(sh);
    sh->rf = sh->font;
    int16_t w = lw(sh);
    giii_fill_rect(c, (giii_rect_t){0, 0, w, STATUS_H}, p.bar);
    char left[24];
    if (sh->st.wall_s > 0) {
        int64_t t = sh->st.wall_s % 86400;
        (void)snprintf(left, sizeof(left), "%02d:%02d", (int)(t / 3600), (int)(t % 3600 / 60));
    } else {
        (void)snprintf(left, sizeof(left), "--:--");
    }
    int16_t ty = (int16_t)((STATUS_H - sh->font->height) / 2);
    text(sh, c, (giii_rect_t){8, ty, 60, sh->font->height}, p.bar_fg, false, left);
    int16_t right = (int16_t)(w - 8);
    if (sh->st.battery <= 100) {
        /* a battery outline, filled to the charge; the number beside it */
        uint16_t fill = sh->st.battery_low ? p.danger : sh->st.charging ? p.accent : p.bar_fg;
        giii_rect_t cell = {(int16_t)(right - 20), 6, 18, 9};
        giii_draw_rect(c, cell, p.sub);
        giii_fill_rect(c, (giii_rect_t){(int16_t)(cell.x + 18), 8, 2, 5}, p.sub);
        giii_fill_rect(
            c, (giii_rect_t){(int16_t)(cell.x + 2), 8, (int16_t)(14 * sh->st.battery / 100), 5},
            fill);
        char pct[16];
        (void)snprintf(pct, sizeof(pct), "%s%u%%", sh->st.charging ? "+" : "", sh->st.battery);
        int rw = giii_text_width(sh->font, pct, strlen(pct));
        right = (int16_t)(cell.x - 6 - rw);
        text(sh, c, (giii_rect_t){right, ty, (int16_t)rw, sh->font->height},
             sh->st.battery_low ? p.danger : p.bar_fg, false, pct);
    }
    (void)right;
    /* indicators no theme can hide */
    int16_t x = 52;
    if (sh->st.camera_in_use) {
        fill_circle(c, x + 4, 10, 4, p.danger);
        x += 12;
    }
    if (sh->st.mic_in_use) {
        fill_circle(c, x + 4, 10, 4, giii_rgb(255, 160, 0));
        x += 12;
    }
    if (sh->st.usb_sending) {
        /* input or MIDI goes to a PC: shown for as long as it lasts, whatever the theme */
        fill_round(c, (giii_rect_t){x, 3, 30, 14}, 7, giii_rgb(255, 160, 0));
        text(sh, c, (giii_rect_t){(int16_t)(x + 7), ty, 22, sh->font->height}, 0x0000, false, "PC");
    } else if (sh->st.usb_exposed || sh->st.usb_link >= 2) {
        text(sh, c, (giii_rect_t){x, ty, 30, sh->font->height}, p.bar_fg, false, "USB");
    }
}

/* An OS update being written: a band at the bottom on every screen, whatever the theme. */
static void draw_os_update(giii_shell_t *sh, giii_canvas_t *c)
{
    if (sh->st.os_update == 0)
        return;
    pal_t p = system_palette(sh);
    sh->rf = system_font(sh);
    int16_t w = lw(sh), h = (int16_t)(sh->rf->height + 10), y = (int16_t)(content_bottom(sh) - h);
    unsigned pct = sh->st.os_update > 101 ? 100u : sh->st.os_update - 1u;
    sh->text_parent = (giii_rect_t){0, y, w, h};
    giii_fill_rect(c, (giii_rect_t){0, y, w, h}, p.surface);
    giii_fill_rect(c, (giii_rect_t){0, (int16_t)(y + h - 3), (int16_t)(w * (int)pct / 100), 3},
                   p.accent);
    char line[96];
    (void)snprintf(line, sizeof(line), "%u%%  %s", pct, tr(sh, S_OS_UPDATING));
    text(sh, c, (giii_rect_t){8, (int16_t)(y + 3), (int16_t)(w - 16), sh->rf->height}, p.bar_fg,
         false, line);
}

/* Where Back (0) and HOME (1) sit in the top bar; left-handed puts Back on the right. */
static giii_rect_t nav_rect(const giii_shell_t *sh, int which)
{
    int slot = sh->prefs.left_handed ? 1 - which : which;
    int16_t x = (int16_t)(slot == 0 ? 2 : lw(sh) - 2 - NAV_BTN);
    return (giii_rect_t){x, (int16_t)(STATUS_H + (TITLE_H - NAV_BTN) / 2), NAV_BTN, NAV_BTN};
}

/* The top bar: Back, the title, HOME. Built-in look on every screen; the console Home has none. */
static void draw_topbar(giii_shell_t *sh, giii_canvas_t *c, bool title)
{
    if (bare_home(sh))
        return;
    pal_t p = system_palette(sh);
    int16_t w = lw(sh);
    if (title) {
        giii_fill_rect(c, (giii_rect_t){0, STATUS_H, w, TITLE_H}, p.bar);
        sh->rf = system_font(sh);
        int16_t inset = (int16_t)(NAV_BTN + 10);
        sh->text_parent = (giii_rect_t){inset, STATUS_H, (int16_t)(w - 2 * inset), TITLE_H};
        text(sh, c,
             (giii_rect_t){inset, (int16_t)(STATUS_H + (TITLE_H - sh->rf->height) / 2),
                           (int16_t)(w - 2 * inset), (int16_t)(sh->rf->height + 2)},
             p.fg, false, sh->title);
    }
    uint16_t knob = sh->prefs.high_contrast ? 0xFFFF : C_RAISED;
    for (int i = 0; i < 2; i++) {
        giii_rect_t b = nav_rect(sh, i);
        int cx = b.x + b.w / 2, cy = b.y + b.h / 2;
        fill_circle(c, cx, cy, 18, knob);
        glyph(c, i == 0 ? G_BACK : G_HOME, cx - 10, cy - 10,
              sh->prefs.high_contrast ? 0x0000 : p.fg, knob);
    }
}

/* --- tiles ----------------------------------------------------------------------------------- */

/* An app icon: the package's own, the theme's, or a built-in square with the first letter. */
static void draw_icon(giii_shell_t *sh, giii_canvas_t *c, int16_t x, int16_t y, int16_t size,
                      const char *id, const char *name, pal_t p)
{
    giii_shell_image_t own;
    if (pkg_image(sh, id, &own)) {
        draw_image_fit(c, &own, (giii_rect_t){x, y, size, size}, size / 4);
        return;
    }
    const giii_shell_image_t *ic = themed(sh) ? &sh->style.icons[GIII_SH_APP] : NULL;
    if (ic != NULL && ic->px != NULL) {
        giii_canvas_t src;
        if (giii_canvas_init(&src, (uint16_t *)ic->px, ic->w, ic->h, ic->w) == GIII_OK) {
            giii_blit(c, x + (size - ic->w) / 2, y + (size - ic->h) / 2, &src,
                      (giii_rect_t){0, 0, ic->w, ic->h}, 0xF81F);
            return;
        }
    }
    fill_round(c, (giii_rect_t){x, y, size, size}, size / 4, p.accent);
    char letter[5] = "";
    const char *q = name;
    uint32_t cp = giii_utf8_next(&q, name + strlen(name));
    size_t n = (size_t)(q - name);
    if (cp != 0 && n < sizeof(letter)) {
        memcpy(letter, name, n);
        letter[n] = '\0';
    }
    int tw = giii_text_width(sh->rf, letter, strlen(letter));
    text(sh, c,
         (giii_rect_t){(int16_t)(x + (size - tw) / 2), (int16_t)(y + (size - sh->rf->height) / 2),
                       (int16_t)tw, (int16_t)(sh->rf->height + 2)},
         p.button_fg, false, letter);
}

/* Grid Home of a theme: small tiles with an icon and the name. */
static void draw_tile(giii_shell_t *sh, giii_canvas_t *c, const giii_shell_row_t *r, lay_t l,
                      bool focused, pal_t p)
{
    if (r == NULL) /* never; tells the analyzer that row_font's NULL case is not this one */
        return;
    sh->text_parent = (giii_rect_t){l.x, l.y, l.w, l.h};
    sh->rf = row_font(sh, r);
    giii_rect_t b = {(int16_t)(l.x + 3), (int16_t)(l.y + 3), (int16_t)(l.w - 6),
                     (int16_t)(l.h - 6)};
    fill_round(c, b, radius(sh, r), p.surface);
    if (focused && (sh->ctl_used || sh->prefs.controller_only)) {
        giii_draw_rect(c, b, p.focus);
    }
    draw_icon(sh, c, (int16_t)(l.x + (l.w - 32) / 2), (int16_t)(l.y + 6), 32, r->sub, r->title, p);
    int tw = giii_text_width(sh->rf, r->title, strlen(r->title));
    int16_t tx = (int16_t)(tw < b.w ? l.x + (l.w - tw) / 2 : b.x + 2);
    text(sh, c,
         (giii_rect_t){tx, (int16_t)(l.y + 42), (int16_t)(tw < b.w - 4 ? tw : b.w - 4),
                       sh->rf->height},
         p.fg, false, r->title);
}

/* The art of a package: its own image, else the theme icon, else its colour and first letter. */
static void draw_art(giii_shell_t *sh, giii_canvas_t *c, giii_rect_t b, int rad, const char *id,
                     const char *name, pal_t p)
{
    giii_shell_image_t own;
    if (pkg_image(sh, id, &own)) {
        fill_round(c, b, rad, p.bg);
        draw_image_fit(c, &own, b, rad);
        return;
    }
    fill_round(c, b, rad, sh->prefs.high_contrast ? p.surface : art_color(id));
    const giii_shell_image_t *ic = themed(sh) ? &sh->style.icons[GIII_SH_APP] : NULL;
    giii_canvas_t src;
    if (ic != NULL && ic->px != NULL && ic->w <= b.w && ic->h <= b.h &&
        giii_canvas_init(&src, (uint16_t *)ic->px, ic->w, ic->h, ic->w) == GIII_OK) {
        giii_blit(c, b.x + (b.w - ic->w) / 2, b.y + (b.h - ic->h) / 2, &src,
                  (giii_rect_t){0, 0, ic->w, ic->h}, 0xF81F);
        return;
    }
    art_letter(sh, c, b, name, p.fg);
}

/* Console Home: an app tile; the current one is large, ringed in the accent colour. */
static void draw_strip(giii_shell_t *sh, giii_canvas_t *c, const giii_shell_row_t *r, lay_t l,
                       bool current, pal_t p)
{
    giii_rect_t b = {l.x, l.y, l.w, l.h};
    if (current) {
        fill_round(c, b, 18, p.focus);
        b = (giii_rect_t){(int16_t)(b.x + 4), (int16_t)(b.y + 4), (int16_t)(b.w - 8),
                          (int16_t)(b.h - 8)};
    }
    draw_art(sh, c, b, current ? 14 : 16, r->sub, r->title, p);
}

/* The name under the console Home's current tile. */
static void draw_strip_caption(giii_shell_t *sh, giii_canvas_t *c, const lay_t *lay, pal_t p)
{
    for (uint8_t i = 0; i < sh->nrows; i++) {
        if (strip_index(sh, i) != sh->strip)
            continue;
        int16_t w = lw(sh);
        int16_t y = (int16_t)(content_top(sh) - sh->scroll + lay[i].y + lay[i].h + 6);
        sh->rf = row_font(sh, &sh->rows[i]);
        sh->text_parent = (giii_rect_t){0, y, w, strip_caption_h(sh)};
        text(sh, c,
             (giii_rect_t){14, (int16_t)(y + 2), (int16_t)(w - 28), (int16_t)(sh->rf->height + 2)},
             p.fg, false, sh->rows[i].title);
        return;
    }
}

/* Library / Store: art over the name; a dot when there is an update. */
static void draw_grid(giii_shell_t *sh, giii_canvas_t *c, const giii_shell_row_t *r, lay_t l,
                      bool focused, pal_t p)
{
    sh->text_parent = (giii_rect_t){l.x, l.y, l.w, l.h};
    sh->rf = row_font(sh, r);
    int16_t fh = (int16_t)(sh->rf->height + 2);
    giii_rect_t art = {(int16_t)(l.x + 3), (int16_t)(l.y + 3), (int16_t)(l.w - 6),
                       (int16_t)(l.h - fh - 12)};
    const giii_sh_pkg_t *pk = r->arg < sh->npkgs ? &sh->pkgs[r->arg] : NULL;
    if (focused && (sh->ctl_used || sh->prefs.controller_only)) {
        fill_round(c, art, 14, p.focus);
        art = (giii_rect_t){(int16_t)(art.x + 3), (int16_t)(art.y + 3), (int16_t)(art.w - 6),
                            (int16_t)(art.h - 6)};
    }
    draw_art(sh, c, art, 12, pk != NULL ? pk->id : r->title, r->title, p);
    if (r->value[0])
        fill_circle(c, art.x + art.w - 9, art.y + 9, 5, p.accent);
    text(sh, c,
         (giii_rect_t){(int16_t)(l.x + 5), (int16_t)(l.y + l.h - fh - 6), (int16_t)(l.w - 10), fh},
         r->disabled ? p.sub : p.fg, false, r->title);
}

/* Console Home: a round button of the dock, its name under it; a count on Notifications. */
static void draw_dock(giii_shell_t *sh, giii_canvas_t *c, const giii_shell_row_t *r, lay_t l,
                      bool focused, pal_t p)
{
    sh->text_parent = (giii_rect_t){l.x, l.y, l.w, l.h};
    sh->rf = row_font(sh, r);
    int cx = l.x + l.w / 2, cy = l.y + 22;
    uint16_t knob = raised(sh);
    if (focused && (sh->ctl_used || sh->prefs.controller_only))
        fill_circle(c, cx, cy, 21, p.focus);
    fill_circle(c, cx, cy, 18, knob);
    int g = r->arg == GIII_SCR_LIBRARY   ? G_LIBRARY
            : r->arg == GIII_SCR_CATALOG ? G_STORE
            : r->arg == GIII_SCR_NOTIFY  ? G_BELL
            : r->arg == GIII_SCR_QUICK   ? G_QUICK
                                         : G_GEAR;
    glyph(c, g, cx - 10, cy - 10, p.fg, knob);
    if (r->value[0]) {
        fill_circle(c, cx + 14, cy - 14, 8, p.accent);
        int vw = giii_text_width(sh->rf, r->value, strlen(r->value));
        if (vw <= 14)
            text(sh, c,
                 (giii_rect_t){(int16_t)(cx + 14 - vw / 2), (int16_t)(cy - 14 - sh->rf->height / 2),
                               (int16_t)vw, sh->rf->height},
                 p.button_fg, false, r->value);
    }
    int tw = giii_text_width(sh->rf, r->title, strlen(r->title));
    if (tw > l.w - 4)
        tw = l.w - 4;
    text(sh, c,
         (giii_rect_t){(int16_t)(cx - tw / 2), (int16_t)(l.y + 43), (int16_t)tw,
                       (int16_t)(l.h - 43 < sh->rf->height ? l.h - 43 : sh->rf->height)},
         p.fg, false, r->title);
}

/* Quick settings: a switch as a large tile, filled in the accent colour while on. */
static void draw_qtile(giii_shell_t *sh, giii_canvas_t *c, const giii_shell_row_t *r, lay_t l,
                       bool focused, pal_t p)
{
    sh->text_parent = (giii_rect_t){l.x, l.y, l.w, l.h};
    sh->rf = row_font(sh, r);
    giii_rect_t b = {(int16_t)(l.x + 3), (int16_t)(l.y + 2), (int16_t)(l.w - 6),
                     (int16_t)(l.h - 4)};
    uint16_t bg = r->on ? p.on : raised(sh);
    if (focused && (sh->ctl_used || sh->prefs.controller_only))
        ring_round(c, b, 16, 3, p.focus, bg);
    else
        fill_round(c, b, 16, bg);
    uint16_t fg = r->on ? p.button_fg : p.fg;
    int16_t fh = (int16_t)(sh->rf->height + 2);
    int lines = text_lines(sh->rf, r->title, b.w - 16);
    int16_t th = (int16_t)(lines * fh);
    text(
        sh, c,
        (giii_rect_t){(int16_t)(b.x + 8), (int16_t)(b.y + (b.h - th) / 2), (int16_t)(b.w - 16), th},
        fg, lines > 1, r->title);
}

/* A Home widget: its own surface, framed; it draws nothing outside it. */
static void draw_widget(giii_shell_t *sh, giii_canvas_t *c, const giii_shell_row_t *r, lay_t l,
                        bool focused, pal_t p)
{
    giii_rect_t b = {(int16_t)(l.x + 2), (int16_t)(l.y + 2), (int16_t)(l.w - 4),
                     (int16_t)(l.h - 4)};
    fill_round(c, b, radius(sh, r), p.surface);
    giii_canvas_t src;
    if (r->img.px != NULL &&
        giii_canvas_init(&src, (uint16_t *)r->img.px, r->img.w, r->img.h, r->img.w) == GIII_OK) {
        giii_blit(c, l.x + 4, l.y + 4, &src, (giii_rect_t){0, 0, r->img.w, r->img.h}, -1);
    }
    if (focused && (sh->ctl_used || sh->prefs.controller_only)) {
        giii_draw_rect(c, b, p.focus);
    }
}

/* --- rows ------------------------------------------------------------------------------------ */

/* A value's position on its bar: "60%" -> 60; -1 when it is not a percentage. */
static int percent_of(const char *v)
{
    size_t n = strlen(v);
    if (n < 2 || v[n - 1] != '%')
        return -1;
    int x = atoi(v);
    return x < 0 ? 0 : x > 100 ? 100 : x;
}

static void draw_row(giii_shell_t *sh, giii_canvas_t *c, const giii_shell_row_t *r, int16_t y,
                     int16_t h, bool focused, pal_t pc, bool on_wall)
{
    sh->text_parent = (giii_rect_t){0, y, lw(sh), h};
    pal_t p = r->sys ? system_palette(sh) : pc;
    sh->rf = row_font(sh, r);
    const giii_font_t *f = sh->rf;
    int16_t w = lw(sh);
    int16_t px = pad(sh, r);
    int rad = radius(sh, r);
    int16_t fh = (int16_t)(f->height + 2);
    bool left = sh->prefs.left_handed;
    bool ring = focused && (sh->ctl_used || sh->prefs.controller_only);
    uint16_t knob = raised(sh);
    giii_rect_t card = {CARD_X, y, (int16_t)(w - 2 * CARD_X), h};
    bool carded = r->kind == R_ITEM || r->kind == R_TOGGLE || r->kind == R_VALUE;
    if (carded || r->sys || (on_wall && r->kind != R_HEADER)) {
        uint16_t bg = r->sys ? p.bg : p.surface;
        if (ring)
            ring_round(c, card, rad, 2, p.focus, bg);
        else
            fill_round(c, card, rad, bg);
    } else if (ring && r->kind != R_BUTTON && r->kind != R_HERO) {
        ring_round(c, card, rad, 2, p.focus, p.bg);
    }
    switch (r->kind) {
    case R_HEADER:
        text(sh, c, (giii_rect_t){px, (int16_t)(y + 3), (int16_t)(w - 2 * px), fh}, p.sub, false,
             r->title);
        break;
    case R_TEXT:
        text(sh, c, (giii_rect_t){px, (int16_t)(y + 4), (int16_t)(w - 2 * px), (int16_t)(h - 4)},
             p.fg, true, r->title);
        break;
    case R_HERO: {
        /* the package's colour and letter, its name and what it is */
        giii_rect_t b = {CARD_X, y, (int16_t)(w - 2 * CARD_X), h};
        uint16_t bg = sh->prefs.high_contrast ? p.surface : art_color(sh->detail.id);
        fill_round(c, b, 16, bg);
        giii_rect_t icon = {(int16_t)(b.x + 12), (int16_t)(b.y + (b.h - 56) / 2), 56, 56};
        fill_round(c, icon, 14, sh->prefs.high_contrast ? p.bg : giii_rgb(14, 15, 18));
        giii_shell_image_t own;
        if (pkg_image(sh, sh->detail.id, &own))
            draw_image_fit(c, &own, icon, 14);
        else
            art_letter(sh, c, icon, r->title, p.fg);
        sh->text_parent = b;
        int16_t tx = (int16_t)(icon.x + icon.w + 12), tw = (int16_t)(b.x + b.w - tx - 10);
        int16_t ty = (int16_t)(b.y + (b.h - 2 * fh) / 2);
        text(sh, c, (giii_rect_t){tx, ty, tw, fh}, p.fg, false, r->title);
        text(sh, c, (giii_rect_t){tx, (int16_t)(ty + fh), tw, fh}, p.sub, false, r->sub);
        break;
    }
    case R_BUTTON: {
        giii_rect_t b = {CARD_X, (int16_t)(y + 2), (int16_t)(w - 2 * CARD_X), (int16_t)(h - 4)};
        /* "cancel" is the quiet way out: neutral, never the accent */
        bool quiet = r->action == A_CANCEL;
        uint16_t bg = r->danger ? p.danger : quiet ? knob : p.button;
        int prad = b.h / 2 < 22 ? b.h / 2 : 22;
        if (themed(sh) && !system_screen(sh) && !r->sys)
            prad = rad;
        if (ring)
            ring_round(c, b, prad, 3, p.fg, bg);
        else
            fill_round(c, b, prad, bg);
        int tw = giii_text_width(f, r->title, strlen(r->title));
        int lines = text_lines(f, r->title, b.w - 16);
        int16_t th = (int16_t)(lines * fh - 2);
        text(sh, c,
             (giii_rect_t){(int16_t)(tw <= b.w - 16 ? b.x + (b.w - tw) / 2 : b.x + 8),
                           (int16_t)(b.y + (b.h - th) / 2),
                           (int16_t)(tw <= b.w - 16 ? tw : b.w - 16), th},
             r->danger ? 0xFFFF
             : quiet   ? p.fg
                       : p.button_fg,
             lines > 1, r->title);
        break;
    }
    case R_TABS: {
        char labels[sizeof(r->sub)];
        (void)snprintf(labels, sizeof(labels), "%s", r->sub);
        char *save = NULL;
        int i = 0;
        int16_t tw4 = (int16_t)((w - 2 * CARD_X) / 4);
        for (char *t = strtok_r(labels, "|", &save); t != NULL; t = strtok_r(NULL, "|", &save)) {
            giii_rect_t b = {(int16_t)(CARD_X + i * tw4 + 2), (int16_t)(y + 4), (int16_t)(tw4 - 4),
                             (int16_t)(h - 8)};
            bool sel = (uint32_t)i == r->arg;
            fill_round(c, b, b.h / 2, sel ? p.button : knob);
            int tw = giii_text_width(f, t, strlen(t));
            if (tw > b.w - 6)
                tw = b.w - 6;
            text(sh, c,
                 (giii_rect_t){(int16_t)(b.x + (b.w - tw) / 2),
                               (int16_t)(b.y + (b.h - f->height) / 2), (int16_t)tw, fh},
                 sel ? p.button_fg : p.fg, false, t);
            i++;
        }
        break;
    }
    default: {
        int16_t ctl_w = (int16_t)(r->kind == R_TOGGLE ? 64 : 0);
        int16_t icon = (int16_t)(large_item(sh, r) ? 40 : 0);
        bool locked = r->action == A_WIFI_AP && r->arg < sh->nwifi && !sh->wifi_aps[r->arg].open;
        int16_t tx = (int16_t)(left && ctl_w ? ctl_w + px : px);
        if (locked) {
            giii_draw_rect(c, (giii_rect_t){tx, (int16_t)(y + 13), 12, 10}, p.sub);
            giii_draw_rect(c, (giii_rect_t){(int16_t)(tx + 3), (int16_t)(y + 8), 6, 7}, p.sub);
            tx = (int16_t)(tx + 20);
        }
        if (icon) {
            draw_icon(sh, c, tx, (int16_t)(y + (h - icon) / 2), icon,
                      r->action == A_LAUNCH ? r->sub : "", r->title, p);
            tx = (int16_t)(tx + icon + 8);
        }
        int16_t tw = (int16_t)(w - 2 * px - ctl_w - (icon ? icon + 8 : 0) - (locked ? 20 : 0));
        uint16_t col = r->danger ? p.danger : r->disabled ? p.sub : p.fg;
        int lines = text_lines(f, r->title, tw);
        int16_t th = (int16_t)(lines * fh);
        bool beside = r->value[0] && value_beside(sh, r);
        int16_t block = (int16_t)(th + (r->sub[0] ? fh : 0) + (r->value[0] && !beside ? fh : 0));
        int16_t ty = (int16_t)(r->kind == R_VALUE ? y + 4 : y + (h - block) / 2);
        text(sh, c, (giii_rect_t){tx, ty, tw, th}, col, lines > 1, r->title);
        if (r->sub[0]) {
            text(sh, c, (giii_rect_t){tx, (int16_t)(ty + th), (int16_t)(w - tx - px), fh}, p.sub,
                 false, r->sub);
        }
        int16_t cy = (int16_t)(r->kind == R_VALUE ? y + h - ROW_H - 4 : y + (h - ROW_H) / 2);
        int16_t cx = px;
        if (r->kind == R_TOGGLE) {
            giii_rect_t sw = {(int16_t)(left ? CARD_X + 10 : w - CARD_X - 10 - 44),
                              (int16_t)(cy + 10), 44, 24};
            fill_round(c, sw, 12, r->on ? p.on : knob);
            fill_circle(c, r->on ? sw.x + sw.w - 12 : sw.x + 12, sw.y + 12, 9,
                        r->on ? p.button_fg : p.sub);
        } else if (r->kind == R_VALUE) {
            /* - [bar, value] + : the same 44 px targets as before, drawn round */
            int16_t mx = (int16_t)(cx + ROW_H / 2), pxr = (int16_t)(w - px - ROW_H / 2);
            int16_t my = (int16_t)(cy + ROW_H / 2);
            fill_circle(c, mx, my, 19, knob);
            glyph(c, G_MINUS, mx - 10, my - 10, p.fg, knob);
            fill_circle(c, pxr, my, 19, knob);
            glyph(c, G_PLUS, pxr - 10, my - 10, p.fg, knob);
            int16_t bx = (int16_t)(cx + ROW_H + 8), bw = (int16_t)(w - 2 * px - 2 * ROW_H - 16);
            int pct = percent_of(r->value);
            int vw = giii_text_width(f, r->value, strlen(r->value));
            if (vw > bw)
                vw = bw;
            if (pct >= 0) {
                text(sh, c,
                     (giii_rect_t){(int16_t)(bx + (bw - vw) / 2), (int16_t)(cy + 4), (int16_t)vw,
                                   fh},
                     p.fg, false, r->value);
                giii_rect_t bar = {bx, (int16_t)(cy + ROW_H - 14), bw, 8};
                fill_round(c, bar, 4, knob);
                if (pct > 0)
                    fill_round(c,
                               (giii_rect_t){bx, bar.y,
                                             (int16_t)(bw * pct / 100 > 8 ? bw * pct / 100 : 8), 8},
                               4, p.accent);
            } else {
                text(sh, c,
                     (giii_rect_t){(int16_t)(bx + (bw - vw) / 2),
                                   (int16_t)(cy + (ROW_H - f->height) / 2), (int16_t)vw, fh},
                     p.fg, false, r->value);
            }
        } else if (r->value[0] && value_beside(sh, r)) {
            int vw = giii_text_width(f, r->value, strlen(r->value));
            text(sh, c, (giii_rect_t){(int16_t)(w - px - vw), ty, (int16_t)vw, fh}, p.sub, false,
                 r->value);
        } else if (r->value[0]) {
            text(sh, c, (giii_rect_t){tx, (int16_t)(ty + th + (r->sub[0] ? fh : 0)), tw, fh}, p.sub,
                 false, r->value);
        }
        break;
    }
    }
    if (themed(sh) && sh->style.separators && !r->sys && r->kind != R_HEADER && !on_wall) {
        giii_fill_rect(c, (giii_rect_t){px, (int16_t)(y + h - 1), (int16_t)(w - 2 * px), 1}, p.sub);
    }
}

static void draw_keyboard(giii_shell_t *sh, giii_canvas_t *c, pal_t p)
{
    /* The field takes the title row; the title shows in it while it is empty. */
    sh->text_parent = (giii_rect_t){0, STATUS_H, lw(sh), TITLE_H};
    sh->rf = system_font(sh);
    int16_t w = lw(sh);
    int16_t inset = (int16_t)(NAV_BTN + 6);
    giii_rect_t field = {inset, (int16_t)(STATUS_H + 4), (int16_t)(w - 2 * inset),
                         (int16_t)(TITLE_H - 8)};
    giii_fill_rect(c, (giii_rect_t){0, STATUS_H, w, TITLE_H}, p.bar);
    ring_round(c, field, field.h / 2, 2, p.accent, p.surface);
    char masked[65];
    const char *end = sh->kb_text + strlen(sh->kb_text), *ptext = sh->kb_text;
    size_t used = 0;
    while (ptext < end) {
        const char *start = ptext;
        (void)giii_utf8_next(&ptext, end);
        if (!sh->capturing && (sh->secret_reveal || (ptext == end && sh->secret_until > sh->now))) {
            size_t bytes = (size_t)(ptext - start);
            memcpy(masked + used, start, bytes);
            used += bytes;
        } else {
            masked[used++] = '*';
        }
    }
    masked[used] = '\0';
    int16_t fh = sh->rf->height;
    giii_rect_t inside = {(int16_t)(field.x + 12), (int16_t)(field.y + (field.h - fh) / 2),
                          (int16_t)(field.w - 24), fh};
    if (sh->kb_text[0] == '\0')
        text(sh, c, inside, p.sub, false, sh->title);
    else
        text(sh, c, inside, p.fg, false, sh->kb_purpose == 2 ? masked : sh->kb_text);
    kb_key_t keys[KB_MAX_KEYS];
    int n = kb_keys(sh, keys);
    for (int idx = 0; idx < n; idx++) {
        const kb_key_t *k = &keys[idx];
        giii_rect_t cell = k->r;
        sh->text_parent = cell;
        giii_rect_t b = {(int16_t)(cell.x + 1), (int16_t)(cell.y + 2), (int16_t)(cell.w - 2),
                         (int16_t)(cell.h - 4)};
        bool on = (k->code == KB_SHIFT || k->code == KB_SYMPAGE) && sh->kb_page != 0;
        bool plain = k->code == KB_CHAR || k->code == KB_CYCLE;
        if (idx == sh->kb_focus && (sh->ctl_used || sh->prefs.controller_only)) {
            fill_round(c, b, 6, p.accent);
        } else if (on) {
            fill_round(c, b, 6, p.fg);
        } else {
            fill_round(c, b, 6, plain ? raised(sh) : p.surface);
        }
        int tw = giii_text_width(sh->rf, k->label, strlen(k->label));
        if (tw > b.w - 2)
            tw = b.w - 2;
        text(sh, c,
             (giii_rect_t){(int16_t)(b.x + (b.w - tw) / 2), (int16_t)(b.y + (b.h - fh) / 2),
                           (int16_t)tw, fh},
             idx == sh->kb_focus && (sh->ctl_used || sh->prefs.controller_only) ? p.button_fg
             : on                                                               ? p.bg
                                                                                : p.fg,
             false, k->label);
    }
}

static void kb_activate_focus(giii_shell_t *sh)
{
    kb_activate(sh, sh->kb_focus);
}

bool giii_shell_render(giii_shell_t *sh)
{
    if (!sh->dirty) {
        return false;
    }
    sh->dirty = false;
    giii_canvas_t *c = sh->screen;
    memset(&sh->metrics, 0, sizeof(sh->metrics));
    bool system = system_screen(sh);
    pal_t p = system ? system_palette(sh) : content_palette(sh);
    int16_t w = lw(sh);
    giii_canvas_reset_clip(c);
    giii_fill_rect(c, (giii_rect_t){0, 0, w, lh(sh)}, p.bg);
    bool on_wall = false;
    if (!system && sh->scr == GIII_SCR_HOME && themed(sh) && sh->style.wallpaper.px != NULL) {
        giii_canvas_t wall;
        const giii_shell_image_t *im = &sh->style.wallpaper;
        if (giii_canvas_init(&wall, (uint16_t *)im->px, im->w, im->h, im->w) == GIII_OK) {
            int16_t top = content_top(sh), bottom = content_bottom(sh);
            giii_canvas_set_clip(c, (giii_rect_t){0, top, w, (int16_t)(bottom - top)});
            giii_blit(c, (w - im->w) / 2, top + (bottom - top - im->h) / 2, &wall,
                      (giii_rect_t){0, 0, im->w, im->h}, -1);
            giii_canvas_reset_clip(c);
            on_wall = true;
        }
    }
    if (sh->scr == GIII_SCR_KEYBOARD) {
        draw_keyboard(sh, c, p);
    } else {
        int16_t top = content_top(sh), bottom = content_bottom(sh);
        giii_canvas_set_clip(c, (giii_rect_t){0, top, w, (int16_t)(bottom - top)});
        lay_t lay[GIII_SHELL_MAX_ROWS];
        (void)layout(sh, lay);
        for (uint8_t i = 0; i < sh->nrows; i++) {
            int16_t y = (int16_t)(top - sh->scroll + lay[i].y);
            if (y + lay[i].h > top && y < bottom) {
                lay_t l = lay[i];
                l.y = y;
                const giii_shell_row_t *r = &sh->rows[i];
                bool f = i == sh->focus;
                if (r->kind == R_WIDGET) {
                    draw_widget(sh, c, r, l, f, p);
                } else if (r->kind == R_DOCK) {
                    draw_dock(sh, c, r, l, f, p);
                } else if (is_strip(sh, r)) {
                    if (l.x < w && l.x + l.w > 0)
                        draw_strip(sh, c, r, l, strip_index(sh, i) == sh->strip, p);
                } else if (is_grid(sh, r)) {
                    draw_grid(sh, c, r, l, f, p);
                } else if (is_qtile(sh, r)) {
                    draw_qtile(sh, c, r, l, f, p);
                } else if (is_tile(sh, r)) {
                    draw_tile(sh, c, r, l, f, p);
                } else {
                    draw_row(sh, c, r, y, lay[i].h, f, p, on_wall);
                }
            }
        }
        if (bare_home(sh))
            draw_strip_caption(sh, c, lay, p);
        giii_canvas_reset_clip(c);
    }
    draw_topbar(sh, c, sh->scr != GIII_SCR_KEYBOARD); /* there the field takes the title */
    if (sh->anim) { /* slide in: the content moves from the right into place */
        int64_t dt = sh->now - sh->anim_t0;
        int64_t total = (int64_t)sh->style.anim_ms * 1000;
        if (dt >= total || total <= 0 || !themed(sh)) {
            sh->anim = false;
        } else {
            int dx = (int)((int64_t)w * (total - dt) * (total - dt) / (total * total));
            int16_t top = content_top(sh), bottom = content_bottom(sh);
            for (int16_t yy = top; yy < bottom && dx > 0; yy++) {
                uint16_t *row = c->px + (size_t)yy * (size_t)c->stride;
                memmove(row + dx, row, (size_t)(w - dx) * sizeof(uint16_t));
                for (int xx = 0; xx < dx; xx++) {
                    row[xx] = p.bg;
                }
            }
            sh->dirty = true;
        }
    }
    draw_status(sh, c);
    draw_os_update(sh, c);
    return true;
}

bool giii_shell_capture(giii_shell_t *sh, giii_canvas_t *dst)
{
    if (sh == NULL || dst == NULL || dst == sh->screen || dst->px == sh->screen->px ||
        dst->w != sh->screen->w || dst->h != sh->screen->h)
        return false;
    giii_canvas_t *screen = sh->screen;
    bool dirty = sh->dirty, anim = sh->anim;
    sh->screen = dst;
    sh->capturing = true;
    sh->dirty = true;
    (void)giii_shell_render(sh);
    sh->screen = screen;
    sh->capturing = false;
    sh->dirty = dirty;
    sh->anim = anim;
    return true;
}

/* --- input --------------------------------------------------------------------------------------
 */

static int row_at(giii_shell_t *sh, int16_t x, int16_t y, int16_t *row_y)
{
    int16_t top = content_top(sh);
    if (y < top || y >= content_bottom(sh)) {
        return -1;
    }
    lay_t lay[GIII_SHELL_MAX_ROWS];
    (void)layout(sh, lay);
    for (uint8_t i = 0; i < sh->nrows; i++) {
        int16_t ry = (int16_t)(top - sh->scroll + lay[i].y);
        if (y >= ry && y < ry + lay[i].h && x >= lay[i].x && x < lay[i].x + lay[i].w) {
            *row_y = ry;
            return i;
        }
    }
    return -1;
}

static int16_t total_height(const giii_shell_t *sh)
{
    lay_t lay[GIII_SHELL_MAX_ROWS];
    return layout(sh, lay);
}

static void clamp_scroll(giii_shell_t *sh)
{
    int16_t max = (int16_t)(total_height(sh) - (content_bottom(sh) - content_top(sh)));
    if (sh->scroll > max) {
        sh->scroll = max;
    }
    if (sh->scroll < 0) {
        sh->scroll = 0;
    }
}

static void tap(giii_shell_t *sh, int16_t x, int16_t y)
{
    int16_t w = lw(sh);
    if (y < STATUS_H) { /* the status bar pulls down quick settings */
        if (sh->scr != GIII_SCR_FIRST_RUN && sh->scr != GIII_SCR_QUICK)
            go(sh, GIII_SCR_QUICK, 0);
        return;
    }
    if (!bare_home(sh) && y < STATUS_H + TITLE_H) {
        for (int which = 0; which < 2; which++) {
            giii_rect_t b = nav_rect(sh, which);
            if (x >= b.x - 4 && x < b.x + b.w + 4) {
                if (which == 0)
                    back(sh);
                else
                    giii_shell_home(sh);
            }
        }
        return;
    }
    if (sh->scr == GIII_SCR_KEYBOARD) {
        (void)kb_hit(sh, x, y);
        return;
    }
    int16_t ry = 0;
    int i = row_at(sh, x, y, &ry);
    if (i < 0 || sh->rows[i].action == A_NONE) {
        return;
    }
    giii_shell_row_t r = sh->rows[i];
    sh->focus = (uint8_t)i;
    if (strip_index(sh, i) >= 0)
        sh->strip = (uint8_t)strip_index(sh, i);
    if (r.kind == R_WIDGET) {
        lay_t lay[GIII_SHELL_MAX_ROWS];
        (void)layout(sh, lay);
        int16_t lx = (int16_t)(x - lay[i].x - 4), ly = (int16_t)(y - ry - 4);
        if (sh->ops.widget_tap != NULL && r.img.w > 0 && r.img.h > 0) {
            if (lx < 0)
                lx = 0;
            if (ly < 0)
                ly = 0;
            if (lx >= r.img.w)
                lx = (int16_t)(r.img.w - 1);
            if (ly >= r.img.h)
                ly = (int16_t)(r.img.h - 1);
            sh->ops.widget_tap(sh->ops.ctx, (uint8_t)r.arg, lx, ly);
        }
        return;
    }
    int part = 0;
    if (r.kind == R_VALUE) {
        int16_t px = pad(sh, &r);
        part = x >= px && x < px + ROW_H ? 1 : x >= w - px - ROW_H && x < w - px ? 2 : 0;
        if (part == 0) {
            return;
        }
    } else if (r.kind == R_TABS) {
        part = x * 4 / w;
    }
    activate(sh, &r, part);
}

static void move_focus(giii_shell_t *sh, int d)
{
    if (sh->scr == GIII_SCR_KEYBOARD) {
        kb_move(sh, d, 0);
        return;
    }
    if (sh->nrows == 0) {
        return; /* nothing to focus, and no layout to read */
    }
    for (int k = 0; k < sh->nrows; k++) {
        int i = (sh->focus + (d > 0 ? 1 + k : -1 - k) + sh->nrows * 4) % sh->nrows;
        if (sh->rows[i].action != A_NONE) {
            sh->focus = (uint8_t)i;
            break;
        }
    }
    if (strip_index(sh, sh->focus) >= 0) /* the focused app becomes the large tile */
        sh->strip = (uint8_t)strip_index(sh, sh->focus);
    /* keep the focused row visible */
    lay_t lay[GIII_SHELL_MAX_ROWS];
    (void)layout(sh, lay);
    int16_t y = lay[sh->focus].y;
    int16_t h = lay[sh->focus].h;
    int16_t view = (int16_t)(content_bottom(sh) - content_top(sh));
    if (y < sh->scroll) {
        sh->scroll = y;
    } else if (y + h > sh->scroll + view) {
        sh->scroll = (int16_t)(y + h - view);
    }
    sh->dirty = true;
}

void giii_shell_input(giii_shell_t *sh, const giii_input_event_t *ev)
{
    if (ev->kind == GIII_IN_POINTER || ev->kind == GIII_IN_TOUCH) {
        if (ev->kind == GIII_IN_TOUCH && ev->code != 0) {
            return; /* only the first contact drives the shell */
        }
        int16_t x = ev->x, y = ev->y;
        if (ev->phase == GIII_PH_DOWN) {
            sh->down = true;
            sh->moved = false;
            sh->x0 = x;
            sh->y0 = y;
            sh->scroll0 = sh->scroll;
            sh->ctl_used = false;
        } else if (ev->phase == GIII_PH_MOVE && sh->down) {
            if (bare_home(sh) && !sh->moved && abs(x - sh->x0) > 12 &&
                abs(x - sh->x0) > abs(y - sh->y0)) {
                sh->moved = true; /* sideways on Home: through the apps, on release */
                sh->hswipe = true;
            } else if (!sh->hswipe && abs(y - sh->y0) > 6) {
                sh->moved = true;
                sh->scroll = (int16_t)(sh->scroll0 - (y - sh->y0));
                clamp_scroll(sh);
                sh->dirty = true;
            }
        } else if (ev->phase == GIII_PH_UP && sh->down) {
            sh->down = false;
            if (sh->hswipe) {
                sh->hswipe = false;
                int n = 0;
                for (uint8_t i = 0; i < sh->nrows; i++)
                    n += is_strip(sh, &sh->rows[i]);
                int steps = -(x - sh->x0) / (STRIP_SMALL + STRIP_GAP);
                if (steps == 0)
                    steps = x < sh->x0 ? 1 : -1;
                int to = sh->strip + steps;
                sh->strip = (uint8_t)(to < 0 ? 0 : to >= n ? (n > 0 ? n - 1 : 0) : to);
                sh->dirty = true;
            } else if (!sh->moved) {
                tap(sh, sh->x0, sh->y0);
            }
        } else if (ev->phase == GIII_PH_CANCEL) {
            sh->down = false;
            sh->hswipe = false;
        }
        return;
    }
    if (ev->kind == GIII_IN_TEXT && sh->scr == GIII_SCR_KEYBOARD) {
        kb_append(sh, ev->text); /* external keyboard / PC input */
        sh->dirty = true;
        return;
    }
    if (ev->kind != GIII_IN_BUTTON || ev->value == 0) {
        return;
    }
    sh->ctl_used = true;
    switch (ev->code) {
    case GIII_BTN_UP:
    case GIII_BTN_DOWN:
        if (sh->scr == GIII_SCR_KEYBOARD)
            kb_move(sh, 0, ev->code == GIII_BTN_UP ? -1 : 1);
        else
            move_focus(sh, ev->code == GIII_BTN_UP ? -1 : 1);
        break;
    case GIII_BTN_LEFT:
        move_focus(sh, -1);
        break;
    case GIII_BTN_RIGHT:
        move_focus(sh, 1);
        break;
    case GIII_BTN_A:
    case GIII_KEY_ENTER:
        if (sh->scr == GIII_SCR_KEYBOARD) {
            if (ev->code == GIII_KEY_ENTER) {
                kb_press(sh, KB_OK, 0, NULL);
            } else {
                kb_activate_focus(sh);
            }
        } else if (sh->focus < sh->nrows && sh->rows[sh->focus].action != A_NONE) {
            giii_shell_row_t r = sh->rows[sh->focus];
            int part = r.kind == R_VALUE ? 2 : r.kind == R_TABS ? (int)((r.arg + 1) % 4) : 0;
            activate(sh, &r, part);
        }
        break;
    case GIII_BTN_X: { /* value rows: decrease */
        if (sh->focus < sh->nrows && sh->rows[sh->focus].kind == R_VALUE) {
            giii_shell_row_t r = sh->rows[sh->focus];
            activate(sh, &r, 1);
        }
        break;
    }
    case GIII_BTN_B:
    case GIII_KEY_ESCAPE:
        back(sh);
        break;
    case GIII_KEY_BACKSPACE:
        if (sh->scr == GIII_SCR_KEYBOARD) {
            kb_delete(sh);
            sh->dirty = true;
        }
        break;
    case GIII_BTN_START:
        if (sh->scr != GIII_SCR_FIRST_RUN) {
            go(sh, GIII_SCR_QUICK, 0);
        }
        break;
    default:
        break;
    }
}

static bool status_equal(const giii_sh_status_t *a, const giii_sh_status_t *b)
{
    return a->battery == b->battery && a->charging == b->charging &&
           a->battery_low == b->battery_low && a->wifi == b->wifi && a->airplane == b->airplane &&
           a->sd_present == b->sd_present && a->camera_in_use == b->camera_in_use &&
           a->mic_in_use == b->mic_in_use && a->usb_exposed == b->usb_exposed &&
           a->sd_exported == b->sd_exported && a->usb_link == b->usb_link &&
           a->usb_mode == b->usb_mode && a->usb_modes == b->usb_modes &&
           a->usb_sending == b->usb_sending && a->os_update == b->os_update &&
           a->wall_s / 60 == b->wall_s / 60 && a->free_bytes == b->free_bytes &&
           a->total_bytes == b->total_bytes;
}

void giii_shell_tick(giii_shell_t *sh, int64_t now_us)
{
    int64_t before_s = (sh->try_until - sh->now) / 1000000;
    int64_t before_p = (sh->prof_try_until - sh->now) / 1000000;
    sh->now = now_us;
    if (sh->secret_until != 0 && now_us >= sh->secret_until) {
        sh->secret_until = 0;
        sh->dirty = true;
    }
    if (sh->ops.wifi_scan_item != NULL &&
        (sh->scr == GIII_SCR_WIRELESS || (sh->scr == GIII_SCR_FIRST_RUN && sh->fr_step == 3)) &&
        now_us - sh->wifi_refreshed >= 1000000) {
        sh->wifi_refreshed = now_us;
        rebuild(sh);
    }
    if (sh->prefs.theme_pending[0]) {
        if (now_us >= sh->try_until) {
            theme_end_trial(sh, false); /* nobody confirmed: the old theme comes back */
        } else if (sh->scr == GIII_SCR_THEME_TRY &&
                   (sh->try_until - now_us) / 1000000 != before_s) {
            rebuild(sh); /* the countdown */
        }
    }
    if (sh->prof_trial) {
        if (now_us >= sh->prof_try_until) {
            profile_end_trial(sh, false); /* nobody confirmed: back to what worked */
        } else if (sh->scr == GIII_SCR_PROFILE_TRY &&
                   (sh->prof_try_until - now_us) / 1000000 != before_p) {
            rebuild(sh); /* the countdown */
        }
    }
    if (sh->launcher_trial) {
        bool still = sh->ops.launcher_trial == NULL || sh->ops.launcher_trial(sh->ops.ctx);
        int64_t before_l = (sh->launcher_until - now_us) / 1000000;
        if (!still || now_us >= sh->launcher_until) {
            /* nobody kept it (or it failed and the OS took Home back): the built-in Home */
            if (still) {
                launcher_end_trial(sh, false);
            } else {
                sh->launcher_trial = false;
                note(sh, 0, 0, "%s", tr(sh, S_LAUNCHER_REVERTED));
            }
            if (sh->scr == GIII_SCR_LAUNCHER_TRY) {
                sh->depth = 0;
                sh->scr = GIII_SCR_HOME;
            }
            rebuild(sh);
        } else if (sh->scr == GIII_SCR_LAUNCHER_TRY && before_l != sh->last_launcher_s) {
            sh->last_launcher_s = before_l;
            rebuild(sh); /* the countdown */
        }
    }
    if (sh->scr == GIII_SCR_HOME && sh->nwidgets && now_us - sh->widget_drawn >= 250000) {
        sh->widget_drawn = now_us; /* widgets change on their own (at most 4 frames a second) */
        sh->dirty = true;
    }
    if (sh->anim) {
        sh->dirty = true;
    }
    static const uint8_t live[] = {
        GIII_SCR_HOME,    GIII_SCR_CATALOG,  GIII_SCR_PRIVACY, GIII_SCR_USB,    GIII_SCR_QUICK,
        GIII_SCR_BATTERY, GIII_SCR_WIRELESS, GIII_SCR_STORAGE, GIII_SCR_PICKER, GIII_SCR_HARDWARE};
    giii_sh_status_t before = sh->st;
    if (sh->ops.status != NULL) {
        sh->ops.status(sh->ops.ctx, &sh->st);
    }
    if (sh->ops.sd_exported != NULL) {
        sh->st.sd_exported = sh->ops.sd_exported(sh->ops.ctx);
    }
    if (!status_equal(&before, &sh->st)) {
        for (size_t i = 0; i < sizeof(live); i++) {
            if (sh->scr == live[i]) {
                rebuild(sh); /* state shown on screen changed (battery, Wi-Fi, catalog...) */
            }
        }
        sh->dirty = true; /* status bar */
    }
}

/* --- lifecycle
 * ------------------------------------------------------------------------------------ */

giii_shell_t *giii_shell_create(const giii_shell_ops_t *ops, giii_canvas_t *screen)
{
    giii_shell_t *sh = calloc(1, sizeof(*sh));
    if (sh == NULL) {
        return NULL;
    }
    sh->ops = *ops;
    sh->screen = screen;
    sh->font = giii_font_builtin(); /* never a theme font: the system parts must stay legible */
    sh->prefs =
        (giii_shell_prefs_t){.lang = GIII_LANG_JA, .scale = 1, .volume = 60, .brightness = 70};
    giii_shell_prefs_t stored;
    if (ops->load != NULL && ops->load(ops->ctx, "shell.prefs", &stored, sizeof(stored)) &&
        (stored.scale == 1 || stored.scale == 2) && stored.lang <= GIII_LANG_EN) {
        sh->prefs = stored;
        /* a save from another build may not end its strings where this one expects */
        sh->prefs.theme[sizeof(sh->prefs.theme) - 1] = '\0';
        sh->prefs.theme_prev[sizeof(sh->prefs.theme_prev) - 1] = '\0';
        sh->prefs.theme_pending[sizeof(sh->prefs.theme_pending) - 1] = '\0';
        for (size_t i = 0; i < sizeof(sh->prefs.favorites) / sizeof(sh->prefs.favorites[0]); i++) {
            sh->prefs.favorites[i][sizeof(sh->prefs.favorites[i]) - 1] = '\0';
        }
        for (size_t i = 0; i < sizeof(sh->prefs.recent) / sizeof(sh->prefs.recent[0]); i++) {
            sh->prefs.recent[i][sizeof(sh->prefs.recent[i]) - 1] = '\0';
        }
    }
    sh->lib_filter = -1;
    sh->rf = sh->font;
    sh->scr = sh->prefs.first_run_done ? GIII_SCR_HOME : GIII_SCR_FIRST_RUN;
    char why[96] = "";
    int err;
    if (sh->prefs.theme_pending[0]) {
        /* the power went (or the OS restarted) while a theme was on trial */
        sh->prefs.theme_pending[0] = '\0';
        save_prefs(sh);
        note(sh, 1, 0, "%s", tr(sh, S_THEME_BOOT_REVERT));
    }
    if (!load_style(sh, sh->prefs.theme, why, sizeof(why), &err) && err != GIII_ERR_UNAVAILABLE &&
        sh->prefs.theme[0]) {
        char name[72];
        find_pkg_name(sh, sh->prefs.theme, name, sizeof(name));
        note(sh, 2, GIII_SCR_LIBRARY, tr(sh, S_THEME_BROKEN), name);
        sh->prefs.theme[0] = '\0';
        save_prefs(sh);
    }
    rebuild(sh);
    return sh;
}

void giii_shell_destroy(giii_shell_t *sh)
{
    if (sh != NULL) {
        if (sh->ops.text_session != NULL)
            sh->ops.text_session(sh->ops.ctx, false, false);
        memset(sh->kb_text, 0, sizeof(sh->kb_text));
        memset(sh->wifi_ssid, 0, sizeof(sh->wifi_ssid));
        free(sh);
    }
}

/* --- queries
 * -------------------------------------------------------------------------------------- */

uint8_t giii_shell_screen(const giii_shell_t *sh)
{
    return sh->scr;
}

const giii_shell_prefs_t *giii_shell_prefs(const giii_shell_t *sh)
{
    return &sh->prefs;
}

size_t giii_shell_rows(const giii_shell_t *sh, const giii_shell_row_t **rows)
{
    *rows = sh->rows;
    return sh->nrows;
}

size_t giii_shell_notes(const giii_shell_t *sh, const giii_shell_note_t **notes)
{
    *notes = sh->notes;
    return sh->nnotes;
}

bool giii_shell_find(giii_shell_t *sh, const char *needle, int part, int16_t *x, int16_t *y)
{
    int16_t top = content_top(sh);
    lay_t lay[GIII_SHELL_MAX_ROWS];
    (void)layout(sh, lay);
    for (uint8_t i = 0; i < sh->nrows; i++) {
        if (sh->rows[i].action != A_NONE && strstr(sh->rows[i].title, needle) != NULL &&
            strip_index(sh, i) >= 0 && strip_index(sh, i) != sh->strip) {
            sh->strip = (uint8_t)strip_index(sh, i); /* swipe to it */
            sh->dirty = true;
            (void)layout(sh, lay);
        }
        int16_t h = lay[i].h, ry = lay[i].y;
        if (sh->rows[i].action != A_NONE && strstr(sh->rows[i].title, needle) != NULL) {
            /* scroll it into view, like a person would */
            int16_t view = (int16_t)(content_bottom(sh) - top);
            if (ry < sh->scroll || ry + h > sh->scroll + view) {
                sh->scroll = (int16_t)(ry + h > view ? ry + h - view : 0);
                clamp_scroll(sh);
                sh->dirty = true;
            }
            int16_t w = lw(sh);
            int16_t px = pad(sh, &sh->rows[i]);
            int16_t lx = (int16_t)(part == 1   ? px + ROW_H / 2
                                   : part == 2 ? w - px - ROW_H / 2
                                               : lay[i].x + lay[i].w / 2);
            *x = lx;
            *y = (int16_t)(top + ry - sh->scroll + (part ? h - ROW_H / 2 - 4 : h / 2));
            return true;
        }
    }
    return false;
}

void giii_shell_nav_point(const giii_shell_t *sh, int which, int16_t *x, int16_t *y)
{
    if (which == 2) { /* quick settings: the console Home's dock button, else the status bar */
        if (bare_home(sh)) {
            lay_t lay[GIII_SHELL_MAX_ROWS];
            (void)layout(sh, lay);
            for (uint8_t i = 0; i < sh->nrows; i++) {
                if (sh->rows[i].kind == R_DOCK && sh->rows[i].arg == GIII_SCR_QUICK) {
                    *x = (int16_t)(lay[i].x + lay[i].w / 2);
                    *y = (int16_t)(content_top(sh) - sh->scroll + lay[i].y + lay[i].h / 2);
                    return;
                }
            }
        }
        *x = (int16_t)(lw(sh) / 2);
        *y = STATUS_H / 2;
        return;
    }
    giii_rect_t b = nav_rect(sh, which);
    *x = (int16_t)(b.x + b.w / 2);
    *y = (int16_t)(b.y + b.h / 2);
}

const char *giii_shell_screen_name(uint8_t screen)
{
    static const char *names[] = {
        "",         "first-run",    "home",         "library",     "catalog",  "detail",
        "settings", "display",      "sound",        "wireless",    "battery",  "language",
        "access",   "privacy",      "app-perms",    "usb",         "storage",  "diag",
        "reset",    "recovery",     "quick",        "notify",      "confirm",  "keyboard",
        "about",    "theme-try",    "profile-plan", "profile-try", "profiles", "extensions",
        "chooser",  "launcher-try", "picker",       "hardware"};
    return screen < GIII_SCR_COUNT ? names[screen] : "?";
}

static void target_metric(giii_shell_layout_metrics_t *out, int16_t w, int16_t h)
{
    out->targets++;
    if (w < out->min_width)
        out->min_width = w;
    if (h < out->min_height)
        out->min_height = h;
}

void giii_shell_layout_metrics(giii_shell_t *sh, giii_shell_layout_metrics_t *out)
{
    *out = sh->metrics;
    out->targets = 0;
    out->min_width = lw(sh);
    out->min_height = lh(sh);
    out->font_height = row_font(sh, NULL)->height;
    if (!bare_home(sh))
        for (int i = 0; i < 2; i++)
            target_metric(out, NAV_BTN, NAV_BTN);
    if (sh->scr == GIII_SCR_KEYBOARD) {
        kb_key_t keys[KB_MAX_KEYS];
        int n = kb_keys(sh, keys);
        for (int i = 0; i < n; i++)
            target_metric(out, keys[i].r.w, keys[i].r.h);
        return;
    }
    lay_t rows[GIII_SHELL_MAX_ROWS];
    (void)layout(sh, rows);
    for (uint8_t i = 0; i < sh->nrows; i++) {
        const giii_shell_row_t *r = &sh->rows[i];
        if (r->action == A_NONE || r->disabled)
            continue;
        if (r->kind == R_VALUE) {
            target_metric(out, ROW_H, ROW_H);
            target_metric(out, ROW_H, ROW_H);
        } else if (r->kind == R_TABS) {
            for (int col = 0; col < 4; col++)
                target_metric(out, (int16_t)(rows[i].w / 4), rows[i].h);
        } else
            target_metric(out, rows[i].w, rows[i].h);
    }
}

bool giii_shell_keyboard_find(giii_shell_t *sh, const char *key, int16_t *x, int16_t *y)
{
    if (sh->scr != GIII_SCR_KEYBOARD || key == NULL)
        return false;
    kb_key_t keys[KB_MAX_KEYS];
    int n = kb_keys(sh, keys);
    for (int i = 0; i < n; i++) {
        if (strcmp(keys[i].label, key) == 0) {
            sh->kb_focus = (uint8_t)i;
            sh->dirty = true;
            *x = (int16_t)(keys[i].r.x + keys[i].r.w / 2);
            *y = (int16_t)(keys[i].r.y + keys[i].r.h / 2);
            return true;
        }
    }
    return false;
}
