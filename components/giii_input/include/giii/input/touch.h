/*
 * Touch panel front end (#13): turns panel frames into raw contacts, a
 * pointer, gestures and on-screen controls, and owns the reserved edge.
 *
 * Reserved edge: contacts that start in the bottom band of the screen (in the
 * current orientation) never reach apps. Swiping up from it is HOME, holding
 * it is the emergency menu. This works with touch alone, whatever the app,
 * mapping or theme does. Soft controls cannot be placed in the band.
 *
 * Only what the panel reports is produced: the FT6336 gives two contacts, so
 * there is no pinch / rotate gesture and no third finger.
 */
#pragma once

#include "giii/input/input.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t x, y; /* panel coordinates (rotation 0) */
    uint8_t id;    /* panel contact id */
} giii_touch_sample_t;

typedef enum {
    GIII_SOFT_BUTTON = 1, /* pressed while the finger stays on it */
    GIII_SOFT_DPAD = 2,   /* 8-way: emits UP/DOWN/LEFT/RIGHT */
} giii_soft_kind_t;

typedef struct {
    uint8_t kind;  /* giii_soft_kind_t */
    uint16_t code; /* button for GIII_SOFT_BUTTON */
    int16_t x, y, w, h;
} giii_soft_control_t;

#define GIII_TOUCH_CONTACTS 2
#define GIII_SOFT_MAX 12

typedef struct {
    int16_t width, height; /* panel size at rotation 0 */
    uint8_t rotation;      /* quarter turns clockwise */
    int16_t edge_band;     /* reserved band height in px */
    int16_t home_swipe_px; /* upward travel from the band that means HOME */
    int16_t tap_slop_px;
    int16_t swipe_px;
    int16_t dpad_dead_px;
    int64_t tap_us, long_us, swipe_us, edge_hold_us;
    bool softpad;
    bool left_handed;
    bool follow_finger;
    uint8_t ncontrols;
    giii_soft_control_t controls[GIII_SOFT_MAX];
} giii_touch_config_t;

typedef enum {
    GIII_TOUCH_ROLE_NONE = 0,
    GIII_TOUCH_ROLE_APP = 1,
    GIII_TOUCH_ROLE_EDGE = 2,
    GIII_TOUCH_ROLE_SOFT = 3,
    GIII_TOUCH_ROLE_DONE = 4, /* consumed by the reserved path */
} giii_touch_role_t;

typedef struct {
    bool active;
    bool primary;
    bool moved;
    bool long_fired;
    uint8_t id;
    uint8_t role;
    uint8_t control;
    uint8_t dpad; /* bit per GIII_BTN_UP..RIGHT currently pressed */
    int16_t x0, y0, x, y, cx, cy;
    int64_t t0;
} giii_touch_contact_t;

typedef struct {
    giii_touch_config_t cfg;
    giii_input_router_t *router;
    uint8_t dev_touch;
    uint8_t dev_soft;
    giii_touch_contact_t c[GIII_TOUCH_CONTACTS];
} giii_touch_t;

/* CoreS3 panel defaults: 320x240, 12 px band, default soft layout (disabled). */
void giii_touch_default_config(giii_touch_config_t *cfg);
/* Default D-pad / A / B / START / SELECT layout for a w x h screen above the band. */
uint8_t giii_touch_default_layout(int16_t w, int16_t h, int16_t band, giii_soft_control_t *out);
/* Checks a layout against the screen in the current orientation. */
giii_err_t giii_touch_check_layout(const giii_touch_config_t *cfg, char *why, size_t why_len);

giii_err_t giii_touch_init(giii_touch_t *t, giii_input_router_t *r, const giii_touch_config_t *cfg);
void giii_touch_frame(giii_touch_t *t, const giii_touch_sample_t *pts, int n, int64_t t_us);
void giii_touch_tick(giii_touch_t *t, int64_t now_us);
/*
 * Settings changes neutralise held input. GIII_OK: applied as given.
 * GIII_ERR_INCOMPATIBLE: the layout did not fit, the default layout is used
 * (why says what was wrong). GIII_ERR_INVALID_ARG: nothing applied.
 */
giii_err_t giii_touch_configure(giii_touch_t *t, const giii_touch_config_t *cfg, char *why,
                                size_t why_len);
void giii_touch_set_rotation(giii_touch_t *t, uint8_t rotation);
void giii_touch_screen_size(const giii_touch_t *t, int16_t *w, int16_t *h);

/* Panel -> screen coordinates for a rotation (exposed for tests and the compositor). */
void giii_touch_rotate(uint8_t rotation, int16_t width, int16_t height, int16_t *x, int16_t *y);

#ifdef __cplusplus
}
#endif
