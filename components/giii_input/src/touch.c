#include <stdio.h>
#include <string.h>

#include "giii/input/touch.h"

void giii_touch_rotate(uint8_t rotation, int16_t width, int16_t height, int16_t *x, int16_t *y)
{
    int16_t px = *x;
    int16_t py = *y;
    switch (rotation & 3u) {
    case 1:
        *x = (int16_t)(height - 1 - py);
        *y = px;
        break;
    case 2:
        *x = (int16_t)(width - 1 - px);
        *y = (int16_t)(height - 1 - py);
        break;
    case 3:
        *x = py;
        *y = (int16_t)(width - 1 - px);
        break;
    default:
        break;
    }
}

static void screen_size(const giii_touch_config_t *cfg, int16_t *w, int16_t *h)
{
    bool turned = (cfg->rotation & 1u) != 0;
    *w = cfg->width;
    *h = cfg->height;
    if (turned) {
        *w = cfg->height;
        *h = cfg->width;
    }
}

void giii_touch_screen_size(const giii_touch_t *t, int16_t *w, int16_t *h)
{
    screen_size(&t->cfg, w, h);
}

uint8_t giii_touch_default_layout(int16_t w, int16_t h, int16_t band, giii_soft_control_t *out)
{
    int16_t pad = (int16_t)(w / 2 - 16 < 120 ? w / 2 - 16 : 120);
    int16_t bottom = (int16_t)(h - band - 8);
    const giii_soft_control_t layout[] = {
        {GIII_SOFT_DPAD, 0, 8, (int16_t)(bottom - pad), pad, pad},
        {GIII_SOFT_BUTTON, GIII_BTN_A, (int16_t)(w - 64), (int16_t)(bottom - 122), 56, 56},
        {GIII_SOFT_BUTTON, GIII_BTN_B, (int16_t)(w - 124), (int16_t)(bottom - 66), 56, 56},
        {GIII_SOFT_BUTTON, GIII_BTN_SELECT, (int16_t)(w / 2 - 56), 8, 52, 28},
        {GIII_SOFT_BUTTON, GIII_BTN_START, (int16_t)(w / 2 + 4), 8, 52, 28},
    };
    memcpy(out, layout, sizeof(layout));
    return (uint8_t)(sizeof(layout) / sizeof(layout[0]));
}

void giii_touch_default_config(giii_touch_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->width = 320;
    cfg->height = 240;
    cfg->edge_band = 12;
    cfg->home_swipe_px = 40;
    cfg->tap_slop_px = 12;
    cfg->swipe_px = 40;
    cfg->dpad_dead_px = 10;
    cfg->tap_us = 300000;
    cfg->long_us = 600000;
    cfg->swipe_us = 800000;
    cfg->edge_hold_us = 2000000;
    cfg->ncontrols =
        giii_touch_default_layout(cfg->width, cfg->height, cfg->edge_band, cfg->controls);
}

static void effective_rect(const giii_touch_config_t *cfg, const giii_soft_control_t *c, int16_t *x,
                           int16_t *y)
{
    int16_t w, h;
    screen_size(cfg, &w, &h);
    *x = c->x;
    if (cfg->left_handed) {
        *x = (int16_t)(w - c->x - c->w);
    }
    *y = c->y;
}

giii_err_t giii_touch_check_layout(const giii_touch_config_t *cfg, char *why, size_t why_len)
{
    int16_t w, h;
    screen_size(cfg, &w, &h);
    if (cfg->width < 32 || cfg->height < 32 || cfg->edge_band < 8 || cfg->edge_band > h / 4) {
        (void)snprintf(why, why_len, "screen or reserved band size out of range");
        return GIII_ERR_INVALID_ARG;
    }
    if (cfg->ncontrols > GIII_SOFT_MAX) {
        (void)snprintf(why, why_len, "too many soft controls (max %d)", GIII_SOFT_MAX);
        return GIII_ERR_INVALID_ARG;
    }
    for (uint8_t i = 0; i < cfg->ncontrols; i++) {
        const giii_soft_control_t *c = &cfg->controls[i];
        if (c->kind != GIII_SOFT_BUTTON && c->kind != GIII_SOFT_DPAD) {
            (void)snprintf(why, why_len, "control %u: unknown kind", (unsigned)i + 1);
            return GIII_ERR_INVALID_ARG;
        }
        if (c->kind == GIII_SOFT_BUTTON && (c->code < GIII_BTN_UP || c->code > GIII_BTN_R3)) {
            (void)snprintf(why, why_len, "control %u: only gamepad buttons (never HOME)",
                           (unsigned)i + 1);
            return GIII_ERR_INVALID_ARG;
        }
        if (c->w < 24 || c->h < 24) {
            (void)snprintf(why, why_len, "control %u: smaller than 24x24 px", (unsigned)i + 1);
            return GIII_ERR_INVALID_ARG;
        }
        if (c->x < 0 || c->y < 0 || c->x + c->w > w || c->y + c->h > h - cfg->edge_band) {
            (void)snprintf(why, why_len, "control %u: outside the screen or in the reserved band",
                           (unsigned)i + 1);
            return GIII_ERR_INVALID_ARG;
        }
        for (uint8_t k = 0; k < i; k++) {
            const giii_soft_control_t *o = &cfg->controls[k];
            if (c->x < o->x + o->w && o->x < c->x + c->w && c->y < o->y + o->h &&
                o->y < c->y + c->h) {
                (void)snprintf(why, why_len, "controls %u and %u overlap", (unsigned)k + 1,
                               (unsigned)i + 1);
                return GIII_ERR_INVALID_ARG;
            }
        }
    }
    return GIII_OK;
}

static void release_contact(giii_touch_t *t, giii_touch_contact_t *c, int64_t ts);

static void release_all(giii_touch_t *t)
{
    for (int i = 0; i < GIII_TOUCH_CONTACTS; i++) {
        if (t->c[i].active) {
            /* Soft buttons go up through the router's neutral; app contacts are cancelled. */
            if (t->c[i].role == GIII_TOUCH_ROLE_APP || t->c[i].role == GIII_TOUCH_ROLE_SOFT) {
                t->c[i].role = GIII_TOUCH_ROLE_DONE;
            }
        }
    }
    giii_input_neutral(t->router);
}

giii_err_t giii_touch_configure(giii_touch_t *t, const giii_touch_config_t *cfg, char *why,
                                size_t why_len)
{
    char tmp[1];
    if (why == NULL) {
        why = tmp;
        why_len = sizeof(tmp);
    }
    giii_touch_config_t next = *cfg;
    next.rotation &= 3u;
    giii_err_t err = giii_touch_check_layout(&next, why, why_len);
    if (err != GIII_OK) {
        /* The layout does not fit (e.g. after a rotation): use the default one instead. */
        int16_t w, h;
        screen_size(&next, &w, &h);
        next.ncontrols = giii_touch_default_layout(w, h, next.edge_band, next.controls);
        char ignored[8];
        if (giii_touch_check_layout(&next, ignored, sizeof(ignored)) != GIII_OK) {
            return GIII_ERR_INVALID_ARG; /* nothing applied */
        }
        err = GIII_ERR_INCOMPATIBLE;
    }
    release_all(t);
    t->cfg = next;
    return err;
}

void giii_touch_set_rotation(giii_touch_t *t, uint8_t rotation)
{
    giii_touch_config_t next = t->cfg;
    next.rotation = rotation & 3u;
    giii_touch_configure(t, &next, NULL, 0);
}

giii_err_t giii_touch_init(giii_touch_t *t, giii_input_router_t *r, const giii_touch_config_t *cfg)
{
    memset(t, 0, sizeof(*t));
    t->router = r;
    char why[64];
    t->cfg = *cfg;
    if (giii_touch_check_layout(cfg, why, sizeof(why)) != GIII_OK) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_input_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.cls = GIII_DEV_TOUCH;
    (void)snprintf(caps.name, sizeof(caps.name), "touch panel");
    caps.touch_points = GIII_TOUCH_CONTACTS;
    giii_err_t err = giii_input_connect(r, &caps, &t->dev_touch);
    if (err != GIII_OK) {
        return err;
    }
    memset(&caps, 0, sizeof(caps));
    caps.cls = GIII_DEV_SOFTPAD;
    (void)snprintf(caps.name, sizeof(caps.name), "on-screen controls");
    caps.buttons = (1u << GIII_BTN_UP) | (1u << GIII_BTN_DOWN) | (1u << GIII_BTN_LEFT) |
                   (1u << GIII_BTN_RIGHT);
    for (uint8_t i = 0; i < cfg->ncontrols; i++) {
        if (cfg->controls[i].kind == GIII_SOFT_BUTTON) {
            caps.buttons |= 1u << cfg->controls[i].code;
        }
    }
    return giii_input_connect(r, &caps, &t->dev_soft);
}

static int hit(const giii_touch_t *t, int16_t x, int16_t y, int16_t margin)
{
    for (uint8_t i = 0; i < t->cfg.ncontrols; i++) {
        const giii_soft_control_t *c = &t->cfg.controls[i];
        int16_t cx, cy;
        effective_rect(&t->cfg, c, &cx, &cy);
        if (x >= cx - margin && x < cx + c->w + margin && y >= cy - margin &&
            y < cy + c->h + margin) {
            return i;
        }
    }
    return -1;
}

static int32_t dist2(int16_t ax, int16_t ay, int16_t bx, int16_t by)
{
    int32_t dx = ax - bx;
    int32_t dy = ay - by;
    return dx * dx + dy * dy;
}

static void dpad_update(giii_touch_t *t, giii_touch_contact_t *c, int64_t ts)
{
    int32_t dx = c->x - c->cx;
    int32_t dy = c->y - c->cy;
    int32_t ax = dx < 0 ? -dx : dx;
    int32_t ay = dy < 0 ? -dy : dy;
    int32_t dead = t->cfg.dpad_dead_px;
    uint8_t want = 0;
    /* tan(22.5 deg) ~ 0.414: within that cone only the dominant direction counts */
    if (ax > dead && ax * 1000 >= ay * 414) {
        want |= (uint8_t)(1u << (dx < 0 ? GIII_BTN_LEFT : GIII_BTN_RIGHT));
    }
    if (ay > dead && ay * 1000 >= ax * 414) {
        want |= (uint8_t)(1u << (dy < 0 ? GIII_BTN_UP : GIII_BTN_DOWN));
    }
    for (unsigned b = GIII_BTN_UP; b <= GIII_BTN_RIGHT; b++) {
        uint8_t bit = (uint8_t)(1u << b);
        if ((want ^ c->dpad) & bit) {
            giii_input_button(t->router, t->dev_soft, (uint16_t)b, (want & bit) != 0, ts);
        }
    }
    c->dpad = want;
}

static bool primary_taken(const giii_touch_t *t)
{
    for (int i = 0; i < GIII_TOUCH_CONTACTS; i++) {
        if (t->c[i].active && t->c[i].primary) {
            return true;
        }
    }
    return false;
}

static void start_contact(giii_touch_t *t, giii_touch_contact_t *c, uint8_t id, int16_t x,
                          int16_t y, int64_t ts)
{
    int16_t w, h;
    screen_size(&t->cfg, &w, &h);
    memset(c, 0, sizeof(*c));
    c->active = true;
    c->id = id;
    c->x0 = c->x = x;
    c->y0 = c->y = y;
    c->t0 = ts;
    uint8_t slot = (uint8_t)(c - t->c);
    if (y >= h - t->cfg.edge_band) {
        c->role = GIII_TOUCH_ROLE_EDGE;
        return;
    }
    int ctl = t->cfg.softpad ? hit(t, x, y, 0) : -1;
    if (ctl >= 0) {
        const giii_soft_control_t *sc = &t->cfg.controls[ctl];
        c->role = GIII_TOUCH_ROLE_SOFT;
        c->control = (uint8_t)ctl;
        if (sc->kind == GIII_SOFT_DPAD) {
            int16_t rx, ry;
            effective_rect(&t->cfg, sc, &rx, &ry);
            c->cx = x;
            c->cy = y;
            if (!t->cfg.follow_finger) {
                c->cx = (int16_t)(rx + sc->w / 2);
                c->cy = (int16_t)(ry + sc->h / 2);
            }
            dpad_update(t, c, ts);
        } else {
            giii_input_button(t->router, t->dev_soft, sc->code, true, ts);
        }
        return;
    }
    c->role = GIII_TOUCH_ROLE_APP;
    giii_input_touch(t->router, t->dev_touch, GIII_IN_TOUCH, GIII_PH_DOWN, slot, slot, x, y, ts);
    if (!primary_taken(t)) {
        c->primary = true;
        giii_input_touch(t->router, t->dev_touch, GIII_IN_POINTER, GIII_PH_DOWN, slot, slot, x, y,
                         ts);
    }
}

static void move_contact(giii_touch_t *t, giii_touch_contact_t *c, int16_t x, int16_t y, int64_t ts)
{
    if (x == c->x && y == c->y) {
        return;
    }
    c->x = x;
    c->y = y;
    int32_t slop = t->cfg.tap_slop_px;
    if (dist2(x, y, c->x0, c->y0) > slop * slop) {
        c->moved = true;
    }
    uint8_t slot = (uint8_t)(c - t->c);
    switch (c->role) {
    case GIII_TOUCH_ROLE_EDGE:
        if (c->y0 - y >= t->cfg.home_swipe_px) {
            release_all(t);
            c->role = GIII_TOUCH_ROLE_DONE;
            giii_input_reserved(t->router, GIII_RESERVED_HOME);
        }
        break;
    case GIII_TOUCH_ROLE_SOFT: {
        const giii_soft_control_t *sc = &t->cfg.controls[c->control];
        if (sc->kind == GIII_SOFT_DPAD) {
            dpad_update(t, c, ts);
        } else if (hit(t, x, y, 16) != c->control) {
            giii_input_button(t->router, t->dev_soft, sc->code, false, ts); /* slid off */
            c->role = GIII_TOUCH_ROLE_DONE;
        }
        break;
    }
    case GIII_TOUCH_ROLE_APP:
        giii_input_touch(t->router, t->dev_touch, GIII_IN_TOUCH, GIII_PH_MOVE, slot, slot, x, y,
                         ts);
        if (c->primary) {
            giii_input_touch(t->router, t->dev_touch, GIII_IN_POINTER, GIII_PH_MOVE, slot, slot, x,
                             y, ts);
        }
        break;
    default:
        break;
    }
}

static void release_contact(giii_touch_t *t, giii_touch_contact_t *c, int64_t ts)
{
    uint8_t slot = (uint8_t)(c - t->c);
    if (c->role == GIII_TOUCH_ROLE_SOFT) {
        const giii_soft_control_t *sc = &t->cfg.controls[c->control];
        if (sc->kind == GIII_SOFT_DPAD) {
            c->x = c->cx;
            c->y = c->cy;
            dpad_update(t, c, ts); /* back to centre: everything up */
        } else {
            giii_input_button(t->router, t->dev_soft, sc->code, false, ts);
        }
    } else if (c->role == GIII_TOUCH_ROLE_APP) {
        giii_input_touch(t->router, t->dev_touch, GIII_IN_TOUCH, GIII_PH_UP, slot, slot, c->x, c->y,
                         ts);
        if (c->primary) {
            giii_input_touch(t->router, t->dev_touch, GIII_IN_POINTER, GIII_PH_UP, slot, slot, c->x,
                             c->y, ts);
            int64_t dt = ts - c->t0;
            int32_t dx = c->x - c->x0;
            int32_t dy = c->y - c->y0;
            int32_t sw = t->cfg.swipe_px;
            uint16_t g = 0;
            if (!c->moved && !c->long_fired && dt <= t->cfg.tap_us) {
                g = GIII_GESTURE_TAP;
            } else if (dt <= t->cfg.swipe_us && dx * dx + dy * dy >= sw * sw) {
                if ((dx < 0 ? -dx : dx) >= (dy < 0 ? -dy : dy)) {
                    g = dx < 0 ? GIII_GESTURE_SWIPE_LEFT : GIII_GESTURE_SWIPE_RIGHT;
                } else {
                    g = dy < 0 ? GIII_GESTURE_SWIPE_UP : GIII_GESTURE_SWIPE_DOWN;
                }
            }
            if (g != 0) {
                giii_input_touch(t->router, t->dev_touch, GIII_IN_GESTURE, 0, slot, g, c->x0, c->y0,
                                 ts);
            }
        }
    }
    memset(c, 0, sizeof(*c));
}

void giii_touch_frame(giii_touch_t *t, const giii_touch_sample_t *pts, int n, int64_t ts)
{
    if (n < 0) {
        n = 0;
    }
    if (n > GIII_TOUCH_CONTACTS) {
        n = GIII_TOUCH_CONTACTS; /* never report more than the panel has */
    }
    for (int i = 0; i < GIII_TOUCH_CONTACTS; i++) {
        giii_touch_contact_t *c = &t->c[i];
        if (!c->active) {
            continue;
        }
        bool present = false;
        for (int k = 0; k < n; k++) {
            present = present || pts[k].id == c->id;
        }
        if (!present) {
            release_contact(t, c, ts);
        }
    }
    int16_t w, h;
    screen_size(&t->cfg, &w, &h);
    for (int k = 0; k < n; k++) {
        int16_t x = (int16_t)(pts[k].x < t->cfg.width ? pts[k].x : t->cfg.width - 1);
        int16_t y = (int16_t)(pts[k].y < t->cfg.height ? pts[k].y : t->cfg.height - 1);
        giii_touch_rotate(t->cfg.rotation, t->cfg.width, t->cfg.height, &x, &y);
        giii_touch_contact_t *c = NULL;
        giii_touch_contact_t *free_c = NULL;
        for (int i = 0; i < GIII_TOUCH_CONTACTS; i++) {
            if (t->c[i].active && t->c[i].id == pts[k].id) {
                c = &t->c[i];
            } else if (!t->c[i].active && free_c == NULL) {
                free_c = &t->c[i];
            }
        }
        if (c != NULL) {
            move_contact(t, c, x, y, ts);
        } else if (free_c != NULL) {
            start_contact(t, free_c, pts[k].id, x, y, ts);
        }
    }
}

void giii_touch_tick(giii_touch_t *t, int64_t now)
{
    for (int i = 0; i < GIII_TOUCH_CONTACTS; i++) {
        giii_touch_contact_t *c = &t->c[i];
        if (!c->active || c->moved) {
            continue;
        }
        if (c->role == GIII_TOUCH_ROLE_EDGE && now - c->t0 >= t->cfg.edge_hold_us) {
            release_all(t);
            c->role = GIII_TOUCH_ROLE_DONE;
            giii_input_reserved(t->router, GIII_RESERVED_EMERGENCY);
        } else if (c->role == GIII_TOUCH_ROLE_APP && c->primary && !c->long_fired &&
                   now - c->t0 >= t->cfg.long_us) {
            c->long_fired = true;
            giii_input_touch(t->router, t->dev_touch, GIII_IN_GESTURE, 0, (uint8_t)i,
                             GIII_GESTURE_LONG_PRESS, c->x0, c->y0, now);
        }
    }
}
