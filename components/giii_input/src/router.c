#include <stdio.h>
#include <string.h>

#include "giii/input/input.h"

#define CONTACT_BIT(c) ((uint8_t)(1u << ((c) & 7u)))

static giii_owner_t receiver_of(const giii_input_router_t *r)
{
    return r->capture != GIII_OWNER_NONE ? r->capture : r->focus;
}

static int64_t now_us(const giii_input_router_t *r)
{
    const giii_platform_t *p = r->cfg.platform;
    return p != NULL && p->monotonic_us != NULL ? p->monotonic_us(p->ctx) : 0;
}

static uint32_t mask_of(const giii_input_router_t *r, giii_owner_t owner)
{
    for (int i = 0; i < GIII_INPUT_MAX_SUBSCRIBERS; i++) {
        if (r->subs[i].owner == owner) {
            return r->subs[i].mask;
        }
    }
    return GIII_IN_MASK_DEFAULT;
}

static giii_input_device_t *dev_of(giii_input_router_t *r, uint8_t dev)
{
    if (dev == 0 || dev > GIII_INPUT_MAX_DEVICES || !r->devices[dev - 1].used) {
        return NULL;
    }
    return &r->devices[dev - 1];
}

static void emit(giii_input_router_t *r, giii_owner_t to, giii_input_event_t *ev)
{
    if (to == GIII_OWNER_NONE || r->cfg.deliver == NULL) {
        return;
    }
    if ((mask_of(r, to) & GIII_IN_MASK(ev->kind)) == 0) {
        return;
    }
    int64_t lat = now_us(r) - ev->t_us;
    if (lat >= 0) {
        r->stats.latency_us_total += lat;
        if (lat > r->stats.latency_us_max) {
            r->stats.latency_us_max = lat;
        }
    }
    r->stats.delivered++;
    r->cfg.deliver(r->cfg.ctx, to, ev);
}

static void emit_simple(giii_input_router_t *r, giii_owner_t to, uint8_t kind, uint8_t dev,
                        uint8_t player, uint16_t code, int32_t value, uint16_t flags, int64_t t)
{
    giii_input_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.device = dev;
    ev.player = player;
    ev.code = code;
    ev.value = value;
    ev.flags = flags;
    ev.t_us = t;
    emit(r, to, &ev);
}

static void action_press(giii_input_router_t *r, giii_owner_t to, uint8_t dev, uint8_t player,
                         uint8_t action, uint16_t flags, int64_t t)
{
    if (action == 0 || action > GIII_INPUT_MAX_ACTIONS || player >= GIII_INPUT_MAX_PLAYERS) {
        return;
    }
    uint8_t *c = &r->action_count[player][action];
    if (*c == UINT8_MAX) {
        return;
    }
    if ((*c)++ == 0) {
        r->action_value[player][action] = 1;
        emit_simple(r, to, GIII_IN_ACTION, dev, player, action, 1, flags, t);
    }
}

static void action_release(giii_input_router_t *r, giii_owner_t to, uint8_t dev, uint8_t player,
                           uint8_t action, uint16_t flags, int64_t t, bool deliver)
{
    if (action == 0 || action > GIII_INPUT_MAX_ACTIONS || player >= GIII_INPUT_MAX_PLAYERS) {
        return;
    }
    uint8_t *c = &r->action_count[player][action];
    if (*c == 0) {
        return;
    }
    if (--(*c) == 0) {
        r->action_value[player][action] = 0;
        if (deliver) {
            emit_simple(r, to, GIII_IN_ACTION, dev, player, action, 0, flags, t);
        }
    }
}

/*
 * Releases what `owner` (or anyone, with GIII_OWNER_NONE) sees held from
 * device `dev` (or every device, with 0). Entries are freed when the device
 * is gone, otherwise kept as suppressed until the physical release.
 */
static void release_held(giii_input_router_t *r, uint8_t dev, giii_owner_t owner, bool free_entries,
                         bool deliver)
{
    int64_t t = now_us(r);
    const uint16_t syn = GIII_INF_SYNTHETIC;
    for (int i = 0; i < GIII_INPUT_MAX_HELD; i++) {
        giii_input_held_t *h = &r->held[i];
        if (!h->used || (dev != 0 && h->dev != dev) ||
            (owner != GIII_OWNER_NONE && h->to != owner)) {
            continue;
        }
        if (!h->suppressed) {
            if (deliver) {
                emit_simple(r, h->to, GIII_IN_BUTTON, h->dev, h->player, h->code, 0, syn, t);
            }
            action_release(r, h->to, h->dev, h->player, h->action, syn, t, deliver);
            action_release(r, h->to, h->dev, h->player, h->long_action, syn | GIII_INF_LONG, t,
                           deliver);
            r->stats.neutral_releases++;
        }
        h->suppressed = true;
        h->action = 0;
        h->long_action = 0;
        h->next_repeat_us = 0;
        if (free_entries) {
            memset(h, 0, sizeof(*h));
        }
    }
    for (int d = 0; d < GIII_INPUT_MAX_DEVICES; d++) {
        giii_input_device_t *dv = &r->devices[d];
        if (!dv->used || (dev != 0 && d + 1 != dev)) {
            continue;
        }
        giii_owner_t to = owner != GIII_OWNER_NONE ? owner : r->receiver;
        for (int a = 1; a < GIII_AXIS_COUNT; a++) {
            giii_input_axis_state_t *s = &dv->axes[a];
            if (s->value != 0 && deliver) {
                emit_simple(r, to, GIII_IN_AXIS, (uint8_t)(d + 1), dv->player, (uint16_t)a, 0, syn,
                            t);
            }
            action_release(r, to, (uint8_t)(d + 1), dv->player, s->neg_action, syn, t, deliver);
            action_release(r, to, (uint8_t)(d + 1), dv->player, s->pos_action, syn, t, deliver);
            if (s->analog_action != 0 && dv->player < GIII_INPUT_MAX_PLAYERS &&
                s->analog_action <= GIII_INPUT_MAX_ACTIONS) {
                if (r->action_value[dv->player][s->analog_action] != 0 && deliver) {
                    emit_simple(r, to, GIII_IN_ACTION, (uint8_t)(d + 1), dv->player,
                                s->analog_action, 0, syn, t);
                }
                r->action_value[dv->player][s->analog_action] = 0;
            }
            memset(s, 0, sizeof(*s));
        }
        uint8_t live = (uint8_t)(dv->contacts_down & (uint8_t)~dv->contacts_blocked);
        if (live != 0 && deliver) {
            for (uint8_t c = 0; c < 8; c++) {
                if (live & CONTACT_BIT(c)) {
                    giii_input_event_t ev;
                    memset(&ev, 0, sizeof(ev));
                    ev.kind = GIII_IN_TOUCH;
                    ev.phase = GIII_PH_CANCEL;
                    ev.device = (uint8_t)(d + 1);
                    ev.code = c;
                    ev.flags = syn;
                    ev.t_us = t;
                    emit(r, to, &ev);
                }
            }
            giii_input_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = GIII_IN_POINTER;
            ev.phase = GIII_PH_CANCEL;
            ev.device = (uint8_t)(d + 1);
            ev.flags = syn;
            ev.t_us = t;
            emit(r, to, &ev);
        }
        dv->contacts_blocked |= dv->contacts_down;
    }
}

static void neutral_all(giii_input_router_t *r)
{
    release_held(r, 0, GIII_OWNER_NONE, false, true);
    /* Counts are per source; after a full neutral nothing may remain pressed. */
    memset(r->action_count, 0, sizeof(r->action_count));
    memset(r->action_value, 0, sizeof(r->action_value));
}

void giii_input_neutral(giii_input_router_t *r)
{
    neutral_all(r);
}

static void update_receiver(giii_input_router_t *r)
{
    giii_owner_t next = receiver_of(r);
    if (next != r->receiver) {
        neutral_all(r);
        r->receiver = next;
    }
}

giii_err_t giii_input_init(giii_input_router_t *r, const giii_input_config_t *cfg)
{
    if (r == NULL || cfg == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(r, 0, sizeof(*r));
    r->cfg = *cfg;
    if (r->cfg.emergency_hold_us <= 0) {
        r->cfg.emergency_hold_us = 2000000;
    }
    r->focus = GIII_OWNER_NONE;
    r->capture = GIII_OWNER_NONE;
    r->receiver = GIII_OWNER_NONE;
    r->text_owner = GIII_OWNER_NONE;
    r->undo_slot = -1;
    for (int i = 0; i < GIII_INPUT_MAX_SUBSCRIBERS; i++) {
        r->subs[i].owner = GIII_OWNER_NONE;
    }
    return GIII_OK;
}

/* --- devices --------------------------------------------------------------- */

static bool is_controller(uint8_t cls)
{
    return cls == GIII_DEV_GPIO || cls == GIII_DEV_USB_HID || cls == GIII_DEV_BLE_HID;
}

giii_err_t giii_input_connect(giii_input_router_t *r, const giii_input_caps_t *caps,
                              uint8_t *out_dev)
{
    if (r == NULL || caps == NULL || caps->cls == 0 || caps->cls >= GIII_DEV_CLASS_COUNT) {
        return GIII_ERR_INVALID_ARG;
    }
    int slot = -1;
    for (int i = 0; i < GIII_INPUT_MAX_DEVICES; i++) {
        if (!r->devices[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        return GIII_ERR_NO_SPACE;
    }
    uint8_t player = 0;
    if (is_controller(caps->cls)) {
        uint8_t taken = 0;
        for (int i = 0; i < GIII_INPUT_MAX_DEVICES; i++) {
            if (r->devices[i].used && is_controller(r->devices[i].caps.cls)) {
                taken |= (uint8_t)(1u << r->devices[i].player);
            }
        }
        while (player < GIII_INPUT_MAX_PLAYERS - 1 && (taken & (1u << player))) {
            player++;
        }
    }
    giii_input_device_t *d = &r->devices[slot];
    memset(d, 0, sizeof(*d));
    d->used = true;
    d->caps = *caps;
    d->caps.name[sizeof(d->caps.name) - 1] = '\0';
    if (d->caps.touch_points > 8) {
        d->caps.touch_points = 8;
    }
    d->player = player;
    uint8_t id = (uint8_t)(slot + 1);
    if (out_dev != NULL) {
        *out_dev = id;
    }
    giii_input_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = GIII_IN_DEVICE;
    ev.phase = GIII_PH_DOWN;
    ev.device = id;
    ev.player = player;
    ev.code = caps->cls;
    ev.value = player;
    ev.t_us = now_us(r);
    emit(r, r->receiver, &ev);
    return GIII_OK;
}

giii_err_t giii_input_disconnect(giii_input_router_t *r, uint8_t dev)
{
    giii_input_device_t *d = dev_of(r, dev);
    if (d == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    release_held(r, dev, GIII_OWNER_NONE, true, true);
    giii_input_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = GIII_IN_DEVICE;
    ev.phase = GIII_PH_UP;
    ev.device = dev;
    ev.player = d->player;
    ev.code = d->caps.cls;
    ev.value = d->player;
    ev.t_us = now_us(r);
    emit(r, r->receiver, &ev);
    memset(d, 0, sizeof(*d));
    return GIII_OK;
}

giii_err_t giii_input_set_player(giii_input_router_t *r, uint8_t dev, uint8_t player)
{
    giii_input_device_t *d = dev_of(r, dev);
    if (d == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (player >= GIII_INPUT_MAX_PLAYERS) {
        return GIII_ERR_INVALID_ARG;
    }
    release_held(r, dev, GIII_OWNER_NONE, false, true);
    d->player = player;
    return GIII_OK;
}

const giii_input_device_t *giii_input_device(const giii_input_router_t *r, uint8_t dev)
{
    return dev_of((giii_input_router_t *)r, dev);
}

/* --- receivers ------------------------------------------------------------- */

void giii_input_set_focus(giii_input_router_t *r, giii_owner_t owner, const char *app_id)
{
    bool app_changed =
        strncmp(r->focus_app, app_id != NULL ? app_id : "", sizeof(r->focus_app)) != 0;
    r->focus = owner;
    (void)snprintf(r->focus_app, sizeof(r->focus_app), "%s", app_id != NULL ? app_id : "");
    if (app_changed && receiver_of(r) == r->receiver) {
        neutral_all(r); /* same owner id, different profile */
    }
    update_receiver(r);
}

giii_err_t giii_input_capture(giii_input_router_t *r, giii_owner_t owner)
{
    if (owner == GIII_OWNER_NONE) {
        return GIII_ERR_INVALID_ARG;
    }
    if (r->capture != GIII_OWNER_NONE && r->capture != owner) {
        return GIII_ERR_BUSY;
    }
    r->capture = owner;
    update_receiver(r);
    return GIII_OK;
}

void giii_input_release_capture(giii_input_router_t *r, giii_owner_t owner)
{
    if (r->capture == owner) {
        r->capture = GIII_OWNER_NONE;
        update_receiver(r);
    }
}

giii_err_t giii_input_subscribe(giii_input_router_t *r, giii_owner_t owner, uint32_t mask)
{
    int free_slot = -1;
    for (int i = 0; i < GIII_INPUT_MAX_SUBSCRIBERS; i++) {
        if (r->subs[i].owner == owner) {
            r->subs[i].mask = mask & GIII_IN_MASK_ALL;
            return GIII_OK;
        }
        if (free_slot < 0 && r->subs[i].owner == GIII_OWNER_NONE) {
            free_slot = i;
        }
    }
    if (free_slot < 0) {
        return GIII_ERR_NO_SPACE;
    }
    r->subs[free_slot].owner = owner;
    r->subs[free_slot].mask = mask & GIII_IN_MASK_ALL;
    return GIII_OK;
}

void giii_input_forget(giii_input_router_t *r, giii_owner_t owner)
{
    /* The owner is gone: drop its holds without delivering anything to it. */
    release_held(r, 0, owner, false, false);
    for (int i = 0; i < GIII_INPUT_MAX_SUBSCRIBERS; i++) {
        if (r->subs[i].owner == owner) {
            r->subs[i].owner = GIII_OWNER_NONE;
        }
    }
    if (r->text_owner == owner) {
        r->text_owner = GIII_OWNER_NONE;
    }
    if (r->receiver == owner) {
        neutral_all(r); /* nothing is delivered: the owner's subscription is gone */
        r->receiver = GIII_OWNER_NONE;
    }
    if (r->capture == owner) {
        r->capture = GIII_OWNER_NONE;
    }
    if (r->focus == owner) {
        r->focus = GIII_OWNER_NONE;
        r->focus_app[0] = '\0';
    }
    update_receiver(r);
}

/* --- profiles ---------------------------------------------------------------- */

const giii_input_profile_t *giii_input_profile_for(const giii_input_router_t *r, const char *app,
                                                   const giii_input_caps_t *caps)
{
    const giii_input_profile_t *best = NULL;
    int best_score = -1;
    for (int i = 0; i < GIII_INPUT_MAX_PROFILES; i++) {
        if (!r->profile_used[i]) {
            continue;
        }
        const giii_input_profile_t *p = &r->profiles[i];
        int score = 0;
        if (p->app[0] != '\0') {
            if (app == NULL || strcmp(p->app, app) != 0) {
                continue;
            }
            score += 8;
        }
        if (p->vid != 0 || p->pid != 0) {
            if (caps == NULL || caps->vid != p->vid || caps->pid != p->pid) {
                continue;
            }
            score += 4;
        }
        if (p->device_class != 0) {
            if (caps == NULL || caps->cls != p->device_class) {
                continue;
            }
            score += 2;
        }
        if (score > best_score) {
            best = p;
            best_score = score;
        }
    }
    return best;
}

static int slot_for(const giii_input_router_t *r, const char *app, uint8_t cls, uint16_t vid,
                    uint16_t pid)
{
    for (int i = 0; i < GIII_INPUT_MAX_PROFILES; i++) {
        const giii_input_profile_t *p = &r->profiles[i];
        if (r->profile_used[i] && strcmp(p->app, app) == 0 && p->device_class == cls &&
            p->vid == vid && p->pid == pid) {
            return i;
        }
    }
    return -1;
}

static giii_err_t apply_profile(giii_input_router_t *r, const giii_input_profile_t *p,
                                int64_t timeout_us, char *why, size_t why_len)
{
    giii_err_t err = giii_input_profile_validate(p, why, why_len);
    if (err != GIII_OK) {
        return err;
    }
    int slot = slot_for(r, p->app, p->device_class, p->vid, p->pid);
    bool was_used = slot >= 0;
    if (slot < 0) {
        for (int i = 0; i < GIII_INPUT_MAX_PROFILES; i++) {
            if (!r->profile_used[i]) {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) {
        if (why != NULL && why_len > 0) {
            (void)snprintf(why, why_len, "no free profile slot (max %d)", GIII_INPUT_MAX_PROFILES);
        }
        return GIII_ERR_NO_SPACE;
    }
    neutral_all(r);
    r->undo = r->profiles[slot];
    r->undo_slot = (int16_t)slot;
    r->undo_was_used = was_used;
    r->profiles[slot] = *p;
    r->profile_used[slot] = true;
    r->preview_deadline_us = timeout_us > 0 ? now_us(r) + timeout_us : 0;
    return GIII_OK;
}

giii_err_t giii_input_set_profile(giii_input_router_t *r, const giii_input_profile_t *p, char *why,
                                  size_t why_len)
{
    return apply_profile(r, p, 0, why, why_len);
}

giii_err_t giii_input_preview_profile(giii_input_router_t *r, const giii_input_profile_t *p,
                                      int64_t timeout_us, char *why, size_t why_len)
{
    return apply_profile(r, p, timeout_us, why, why_len);
}

void giii_input_confirm_profile(giii_input_router_t *r)
{
    r->preview_deadline_us = 0;
}

giii_err_t giii_input_undo_profile(giii_input_router_t *r)
{
    if (r->undo_slot < 0) {
        return GIII_ERR_NOT_FOUND;
    }
    neutral_all(r);
    int slot = r->undo_slot;
    r->profiles[slot] = r->undo;
    r->profile_used[slot] = r->undo_was_used;
    r->undo_slot = -1;
    r->preview_deadline_us = 0;
    return GIII_OK;
}

giii_err_t giii_input_remove_profile(giii_input_router_t *r, const char *app, uint8_t device_class)
{
    for (int i = 0; i < GIII_INPUT_MAX_PROFILES; i++) {
        const giii_input_profile_t *p = &r->profiles[i];
        if (r->profile_used[i] && strcmp(p->app, app != NULL ? app : "") == 0 &&
            p->device_class == device_class) {
            neutral_all(r);
            r->undo = *p;
            r->undo_slot = (int16_t)i;
            r->undo_was_used = true;
            r->profile_used[i] = false;
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

static const giii_input_profile_t *active_profile(const giii_input_router_t *r,
                                                  const giii_input_device_t *d)
{
    /* System overlays (capture) always use the defaults, never an app's mapping. */
    const char *app = r->capture == GIII_OWNER_NONE ? r->focus_app : "";
    return giii_input_profile_for(r, app, &d->caps);
}

/* --- sources ------------------------------------------------------------------ */

static void reserved(giii_input_router_t *r, giii_reserved_t what)
{
    neutral_all(r);
    if (what == GIII_RESERVED_HOME) {
        r->stats.reserved_home++;
    } else {
        r->stats.reserved_emergency++;
    }
    if (r->cfg.reserved != NULL) {
        r->cfg.reserved(r->cfg.ctx, what);
    }
}

void giii_input_reserved(giii_input_router_t *r, giii_reserved_t what)
{
    if (what == GIII_RESERVED_HOME || what == GIII_RESERVED_EMERGENCY) {
        reserved(r, what);
    }
}

static giii_input_held_t *find_held(giii_input_router_t *r, uint8_t dev, uint16_t code)
{
    for (int i = 0; i < GIII_INPUT_MAX_HELD; i++) {
        if (r->held[i].used && r->held[i].dev == dev && r->held[i].code == code) {
            return &r->held[i];
        }
    }
    return NULL;
}

static const giii_binding_t *find_binding(const giii_input_profile_t *p, uint8_t cls, uint16_t code)
{
    if (p == NULL) {
        return NULL;
    }
    for (int i = 0; i < p->nbind && i < GIII_INPUT_MAX_BINDINGS; i++) {
        const giii_binding_t *b = &p->bind[i];
        if (b->code == code && (b->device_class == 0 || b->device_class == cls)) {
            return b;
        }
    }
    return NULL;
}

static void key_text(giii_input_router_t *r, uint8_t dev, uint16_t code, int64_t t);

void giii_input_button(giii_input_router_t *r, uint8_t dev, uint16_t code, bool pressed,
                       int64_t t_us)
{
    giii_input_device_t *d = dev_of(r, dev);
    if (d == NULL || !giii_input_code_valid(code)) {
        return;
    }
    if (code == GIII_BTN_HOME) {
        /* Reserved: handled before any mapping and never delivered to apps. */
        if (pressed && !r->home_held) {
            r->home_held = true;
            r->home_emergency_fired = false;
            r->home_down_us = t_us;
            neutral_all(r);
        } else if (!pressed && r->home_held) {
            r->home_held = false;
            if (!r->home_emergency_fired) {
                reserved(r, GIII_RESERVED_HOME);
            }
        }
        return;
    }
    if (code == GIII_KEY(0xE1) || code == GIII_KEY(0xE5)) {
        r->text_shift = pressed;
    }
    giii_input_held_t *h = find_held(r, dev, code);
    if (!pressed) {
        if (h == NULL) {
            return;
        }
        if (h->suppressed) {
            r->stats.suppressed++;
        } else {
            emit_simple(r, h->to, GIII_IN_BUTTON, dev, h->player, code, 0, 0, t_us);
            action_release(r, h->to, dev, h->player, h->action, 0, t_us, true);
            action_release(r, h->to, dev, h->player, h->long_action, GIII_INF_LONG, t_us, true);
        }
        memset(h, 0, sizeof(*h));
        return;
    }
    if (h != NULL) {
        return; /* already down (bouncing source / duplicate report) */
    }
    for (int i = 0; i < GIII_INPUT_MAX_HELD; i++) {
        if (!r->held[i].used) {
            h = &r->held[i];
            break;
        }
    }
    if (h == NULL) {
        r->stats.suppressed++;
        return; /* untracked presses are dropped: an untracked release could leave them stuck */
    }
    memset(h, 0, sizeof(*h));
    h->used = true;
    h->dev = dev;
    h->code = code;
    h->player = d->player;
    h->down_us = t_us;
    h->to = r->receiver;
    if (r->receiver == GIII_OWNER_NONE || r->home_held) {
        h->suppressed = true;
        r->stats.suppressed++;
        return;
    }
    emit_simple(r, h->to, GIII_IN_BUTTON, dev, h->player, code, 1, 0, t_us);
    const giii_input_profile_t *p = active_profile(r, d);
    const giii_binding_t *b = find_binding(p, d->caps.cls, code);
    if (b != NULL) {
        h->action = b->action;
        h->long_action = 0;
        h->bind_flags = b->flags;
        if (b->long_action != 0) {
            h->long_us = (int64_t)p->long_press_ms * 1000;
        }
        if ((b->flags & GIII_INPUT_BIND_REPEAT) && p->repeat_delay_ms > 0) {
            h->next_repeat_us = t_us + (int64_t)p->repeat_delay_ms * 1000;
            h->repeat_interval_us = (int64_t)p->repeat_interval_ms * 1000;
        }
        action_press(r, h->to, dev, h->player, h->action, 0, t_us);
    }
    if (d->caps.keyboard) {
        key_text(r, dev, code, t_us);
    }
}

static int32_t clamp_axis(uint8_t axis, int32_t v)
{
    int32_t lo = (axis == GIII_AXIS_LT || axis == GIII_AXIS_RT) ? 0 : -32767;
    return v < lo ? lo : (v > 32767 ? 32767 : v);
}

static int32_t apply_dead_zone(int32_t v, uint16_t dz)
{
    int32_t mag = v < 0 ? -v : v;
    if (mag <= dz) {
        return 0;
    }
    int32_t out = (int32_t)(((int64_t)(mag - dz) * 32767) / (32767 - dz));
    return v < 0 ? -out : out;
}

static const giii_axis_binding_t *find_axis_binding(const giii_input_profile_t *p, uint8_t cls,
                                                    uint8_t axis)
{
    if (p == NULL) {
        return NULL;
    }
    for (int i = 0; i < p->naxes && i < GIII_INPUT_MAX_AXIS_BINDINGS; i++) {
        const giii_axis_binding_t *b = &p->axes[i];
        if (b->axis == axis && (b->device_class == 0 || b->device_class == cls)) {
            return b;
        }
    }
    return NULL;
}

void giii_input_axis(giii_input_router_t *r, uint8_t dev, uint8_t axis, int32_t value, int64_t t_us)
{
    giii_input_device_t *d = dev_of(r, dev);
    if (d == NULL || axis == 0 || axis >= GIII_AXIS_COUNT) {
        return;
    }
    giii_input_axis_state_t *s = &d->axes[axis];
    int32_t v = clamp_axis(axis, value);
    if (v == s->value) {
        return;
    }
    s->value = (int16_t)v;
    giii_owner_t to = r->receiver;
    if (to == GIII_OWNER_NONE || r->home_held) {
        return;
    }
    emit_simple(r, to, GIII_IN_AXIS, dev, d->player, axis, v, 0, t_us);
    const giii_axis_binding_t *b = find_axis_binding(active_profile(r, d), d->caps.cls, axis);
    if (b == NULL) {
        return;
    }
    int32_t m = apply_dead_zone(b->invert ? -v : v, b->dead_zone);
    int32_t th = b->threshold != 0 ? b->threshold : 16384;
    uint8_t want_neg = m < -th ? b->action_neg : 0;
    uint8_t want_pos = m > th ? b->action_pos : 0;
    if (s->neg_action != want_neg) {
        action_release(r, to, dev, d->player, s->neg_action, 0, t_us, true);
        action_press(r, to, dev, d->player, want_neg, 0, t_us);
        s->neg_action = want_neg;
    }
    if (s->pos_action != want_pos) {
        action_release(r, to, dev, d->player, s->pos_action, 0, t_us, true);
        action_press(r, to, dev, d->player, want_pos, 0, t_us);
        s->pos_action = want_pos;
    }
    uint8_t aa = b->action_analog;
    if (aa != 0 && aa <= GIII_INPUT_MAX_ACTIONS && d->player < GIII_INPUT_MAX_PLAYERS) {
        s->analog_action = aa;
        if (r->action_value[d->player][aa] != m) {
            r->action_value[d->player][aa] = m;
            emit_simple(r, to, GIII_IN_ACTION, dev, d->player, aa, m, 0, t_us);
        }
    }
}

void giii_input_touch(giii_input_router_t *r, uint8_t dev, uint8_t kind, uint8_t phase,
                      uint8_t contact, uint16_t code, int16_t x, int16_t y, int64_t t_us)
{
    giii_input_device_t *d = dev_of(r, dev);
    if (d == NULL ||
        (kind != GIII_IN_TOUCH && kind != GIII_IN_POINTER && kind != GIII_IN_GESTURE)) {
        return;
    }
    uint8_t bit = CONTACT_BIT(contact);
    if (kind == GIII_IN_TOUCH) {
        if (phase == GIII_PH_DOWN) {
            d->contacts_down |= bit;
            d->contacts_blocked &= (uint8_t)~bit;
            if (r->receiver == GIII_OWNER_NONE || r->home_held) {
                d->contacts_blocked |= bit;
            }
        } else if (phase == GIII_PH_UP || phase == GIII_PH_CANCEL) {
            d->contacts_down &= (uint8_t)~bit;
        }
    }
    /* A contact that began before the receiver changed stays with nobody. */
    if (d->contacts_blocked & bit) {
        if (kind == GIII_IN_TOUCH && phase == GIII_PH_UP) {
            r->stats.suppressed++;
        }
        return;
    }
    giii_input_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.phase = phase;
    ev.device = dev;
    ev.player = d->player;
    ev.code = kind == GIII_IN_GESTURE ? code : contact;
    ev.x = x;
    ev.y = y;
    ev.t_us = t_us;
    emit(r, r->receiver, &ev);
}

/* --- text ------------------------------------------------------------------------ */

giii_err_t giii_input_text_begin(giii_input_router_t *r, giii_owner_t owner, bool secret)
{
    if (owner == GIII_OWNER_NONE) {
        return GIII_ERR_INVALID_ARG;
    }
    if (r->text_owner != GIII_OWNER_NONE && r->text_owner != owner) {
        return GIII_ERR_BUSY;
    }
    r->text_owner = owner;
    r->text_secret = secret;
    return GIII_OK;
}

void giii_input_text_end(giii_input_router_t *r, giii_owner_t owner)
{
    if (r->text_owner == owner) {
        r->text_owner = GIII_OWNER_NONE;
        r->text_secret = false;
    }
}

static size_t utf8_cut(const char *s, size_t len, size_t max)
{
    if (len <= max) {
        return len;
    }
    size_t n = max;
    while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80) {
        n--; /* never split a multi-byte sequence */
    }
    return n == 0 ? max : n;
}

giii_err_t giii_input_text(giii_input_router_t *r, uint8_t dev, const char *utf8, int64_t t_us)
{
    giii_input_device_t *d = dev_of(r, dev);
    if (d == NULL || utf8 == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    if (r->text_owner == GIII_OWNER_NONE || r->text_owner != r->receiver) {
        return GIII_ERR_STATE;
    }
    size_t len = strlen(utf8);
    while (len > 0) {
        size_t n = utf8_cut(utf8, len, GIII_INPUT_TEXT_MAX - 1);
        giii_input_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.kind = GIII_IN_TEXT;
        ev.device = dev;
        ev.player = d->player;
        ev.flags = r->text_secret ? GIII_INF_SECRET : 0;
        ev.t_us = t_us;
        memcpy(ev.text, utf8, n);
        ev.value = (int32_t)n;
        emit(r, r->receiver, &ev);
        utf8 += n;
        len -= n;
    }
    return GIII_OK;
}

/* US layout, HID usages 0x04..0x38. */
static const char k_plain[] = "abcdefghijklmnopqrstuvwxyz1234567890\n\0\0\t -=[]\\\0;'`,./";
static const char k_shift[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\n\0\0\t _+{}|\0:\"~<>?";

static void key_text(giii_input_router_t *r, uint8_t dev, uint16_t code, int64_t t)
{
    if (r->text_owner == GIII_OWNER_NONE || r->text_owner != r->receiver) {
        return;
    }
    if (code < GIII_KEY(0x04) || code > GIII_KEY(0x38)) {
        return;
    }
    size_t i = (size_t)(code - GIII_KEY(0x04));
    char c = k_plain[i];
    if (r->text_shift) {
        c = k_shift[i];
    }
    if (c == '\0' || c == '\n' || c == '\t') {
        return; /* enter / tab / backspace stay key events */
    }
    char s[2] = {c, '\0'};
    giii_input_text(r, dev, s, t);
}

/* --- time ------------------------------------------------------------------------- */

void giii_input_tick(giii_input_router_t *r, int64_t now)
{
    if (r->preview_deadline_us != 0 && now >= r->preview_deadline_us) {
        giii_input_undo_profile(r); /* not confirmed in time: back to what worked */
    }
    if (r->home_held && !r->home_emergency_fired &&
        now - r->home_down_us >= r->cfg.emergency_hold_us) {
        r->home_emergency_fired = true;
        reserved(r, GIII_RESERVED_EMERGENCY);
    }
    for (int i = 0; i < GIII_INPUT_MAX_HELD; i++) {
        giii_input_held_t *h = &r->held[i];
        if (!h->used || h->suppressed) {
            continue;
        }
        if (h->next_repeat_us != 0 && now >= h->next_repeat_us) {
            emit_simple(r, h->to, GIII_IN_BUTTON, h->dev, h->player, h->code, 1, GIII_INF_REPEAT,
                        now);
            if (h->action != 0) {
                emit_simple(r, h->to, GIII_IN_ACTION, h->dev, h->player, h->action, 1,
                            GIII_INF_REPEAT, now);
            }
            int64_t step = h->repeat_interval_us > 0 ? h->repeat_interval_us : 100000;
            while (h->next_repeat_us <= now) {
                h->next_repeat_us += step; /* a late tick never bursts repeats */
            }
        }
        if (h->long_us > 0 && !h->long_fired && now - h->down_us >= h->long_us) {
            h->long_fired = true;
            giii_input_device_t *d = dev_of(r, h->dev);
            const giii_binding_t *b =
                d != NULL ? find_binding(active_profile(r, d), d->caps.cls, h->code) : NULL;
            if (b != NULL && b->long_action != 0) {
                h->long_action = b->long_action;
                action_press(r, h->to, h->dev, h->player, h->long_action, GIII_INF_LONG, now);
            }
        }
    }
}

bool giii_input_action_down(const giii_input_router_t *r, uint8_t player, uint8_t action)
{
    if (player >= GIII_INPUT_MAX_PLAYERS || action == 0 || action > GIII_INPUT_MAX_ACTIONS) {
        return false;
    }
    return r->action_count[player][action] > 0 || r->action_value[player][action] != 0;
}

int32_t giii_input_action_value(const giii_input_router_t *r, uint8_t player, uint8_t action)
{
    if (player >= GIII_INPUT_MAX_PLAYERS || action == 0 || action > GIII_INPUT_MAX_ACTIONS) {
        return 0;
    }
    return r->action_value[player][action];
}

/* --- logging ------------------------------------------------------------------------ */

static const char *const k_kind[] = {"?",    "touch", "pointer", "gesture", "button",
                                     "axis", "text",  "action",  "device"};

size_t giii_input_describe(const giii_input_event_t *ev, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    const char *kind = ev->kind < GIII_IN_KIND_COUNT ? k_kind[ev->kind] : "?";
    int n;
    if (ev->kind == GIII_IN_TEXT) {
        if (ev->flags & GIII_INF_SECRET) {
            n = snprintf(out, cap, "kind=text dev=%u secret(%u bytes)", ev->device,
                         (unsigned)strnlen(ev->text, sizeof(ev->text)));
        } else {
            n = snprintf(out, cap, "kind=text dev=%u text=\"%.*s\"", ev->device,
                         (int)sizeof(ev->text), ev->text);
        }
    } else {
        n = snprintf(out, cap,
                     "kind=%s dev=%u player=%u phase=%u code=%u value=%ld x=%d y=%d%s%s%s", kind,
                     ev->device, ev->player, ev->phase, ev->code, (long)ev->value, ev->x, ev->y,
                     (ev->flags & GIII_INF_REPEAT) ? " repeat" : "",
                     (ev->flags & GIII_INF_LONG) ? " long" : "",
                     (ev->flags & GIII_INF_SYNTHETIC) ? " synthetic" : "");
    }
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}
