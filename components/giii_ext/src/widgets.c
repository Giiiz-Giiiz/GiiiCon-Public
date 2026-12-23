/* The Home widget host (#25): which widgets run, at what rate, and what happens when they fail. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/core/event.h"
#include "giii/ext.h"
#include "giii/input/input.h"

#define RETRY_US (5LL * 1000 * 1000) /* a widget that ended is tried again after this */

void giii_widgets_init(giii_widgets_t *w, giii_ext_registry_t *reg, const giii_widget_ops_t *ops)
{
    memset(w, 0, sizeof(*w));
    w->reg = reg;
    w->ops = *ops;
}

static void stop_slot(giii_widgets_t *w, giii_widget_slot_t *s)
{
    if (s->owner != 0 && w->ops.stop != NULL) {
        w->ops.stop(w->ops.ctx, s->owner);
    }
    s->owner = 0;
    s->suspended = false;
}

static void free_slot(giii_widgets_t *w, giii_widget_slot_t *s)
{
    stop_slot(w, s);
    free(s->px);
    memset(s, 0, sizeof(*s));
}

void giii_widgets_stop_all(giii_widgets_t *w)
{
    for (uint8_t i = 0; i < w->n; i++) {
        free_slot(w, &w->slot[i]);
    }
    w->n = 0;
}

static bool same(const giii_ext_t *e, const char *key)
{
    char k[100];
    (void)snprintf(k, sizeof(k), "%.64s/%.32s", e->pkg, e->id);
    return strcmp(k, key) == 0;
}

void giii_widgets_set(giii_widgets_t *w, const char *const *ids, uint8_t n)
{
    giii_ext_handle_t want[GIII_WIDGETS_MAX];
    uint8_t nw = 0;
    if (ids == NULL) {
        for (uint32_t i = 0;
             nw < GIII_WIDGETS_MAX && giii_ext_nth(w->reg, GIII_EP_HOME_WIDGET, i, true, &want[nw]);
             i++) {
            nw++;
        }
    } else {
        for (uint8_t k = 0; k < n && nw < GIII_WIDGETS_MAX; k++) {
            giii_ext_handle_t h;
            for (uint32_t i = 0; giii_ext_nth(w->reg, GIII_EP_HOME_WIDGET, i, true, &h); i++) {
                if (same(giii_ext_get(w->reg, h), ids[k])) {
                    want[nw++] = h;
                    break;
                }
            }
        }
    }
    /* keep the ones that stay (their state and surface), drop the rest */
    giii_widget_slot_t next[GIII_WIDGETS_MAX];
    memset(next, 0, sizeof(next));
    for (uint8_t k = 0; k < nw; k++) {
        for (uint8_t i = 0; i < w->n; i++) {
            if (w->slot[i].h.idx == want[k].idx && w->slot[i].h.gen == want[k].gen &&
                w->slot[i].px != NULL) {
                next[k] = w->slot[i];
                w->slot[i].px = NULL;
                w->slot[i].owner = 0;
            }
        }
        next[k].h = want[k];
    }
    for (uint8_t i = 0; i < w->n; i++) {
        free_slot(w, &w->slot[i]);
    }
    memcpy(w->slot, next, sizeof(next));
    w->n = nw;
    w->reg_gen = w->reg->generation;
}

/* Appends the enabled widgets of `pkg` (NULL: of any package) not taken yet. */
static void take(giii_widgets_t *w, const char *pkg, char keys[][100], uint8_t *n)
{
    giii_ext_handle_t h;
    for (uint32_t i = 0;
         *n < GIII_WIDGETS_MAX && giii_ext_nth(w->reg, GIII_EP_HOME_WIDGET, i, true, &h); i++) {
        const giii_ext_t *e = giii_ext_get(w->reg, h);
        if (pkg != NULL && strcmp(e->pkg, pkg) != 0)
            continue;
        char key[100];
        (void)snprintf(key, sizeof(key), "%.64s/%.32s", e->pkg, e->id);
        bool taken = false;
        for (uint8_t k = 0; k < *n; k++)
            taken = taken || strcmp(keys[k], key) == 0;
        if (!taken)
            memcpy(keys[(*n)++], key, sizeof(key));
    }
}

void giii_widgets_order(giii_widgets_t *w, const char *pkgs)
{
    char keys[GIII_WIDGETS_MAX][100];
    uint8_t n = 0;
    for (const char *p = pkgs != NULL ? pkgs : ""; *p != '\0';) {
        size_t len = strcspn(p, ",");
        char pkg[65];
        (void)snprintf(pkg, sizeof(pkg), "%.*s", (int)(len < 64 ? len : 64), p);
        take(w, pkg, keys, &n);
        p += len + (p[len] == ',' ? 1 : 0);
    }
    take(w, NULL, keys, &n);
    const char *ids[GIII_WIDGETS_MAX];
    for (uint8_t k = 0; k < n; k++)
        ids[k] = keys[k];
    giii_widgets_set(w, ids, n);
}

giii_err_t giii_widgets_up(const giii_widgets_t *w, giii_ext_handle_t h, char *pkgs, size_t cap)
{
    /* the packages in Home order, each once */
    const char *order[GIII_WIDGETS_MAX];
    uint8_t n = 0;
    int at = -1;
    const giii_ext_t *me = giii_ext_get(w->reg, h);
    if (me == NULL || giii_widgets_pos(w, h) < 0)
        return GIII_ERR_NOT_FOUND;
    for (uint8_t i = 0; i < w->n; i++) {
        const giii_ext_t *e = giii_ext_get(w->reg, w->slot[i].h);
        bool seen = e == NULL;
        for (uint8_t k = 0; k < n && !seen; k++)
            seen = strcmp(order[k], e->pkg) == 0;
        if (seen)
            continue;
        if (strcmp(e->pkg, me->pkg) == 0)
            at = n;
        order[n++] = e->pkg;
    }
    if (at > 0) {
        const char *t = order[at - 1];
        order[at - 1] = order[at];
        order[at] = t;
    }
    size_t used = 0;
    pkgs[0] = '\0';
    for (uint8_t k = 0; k < n; k++) {
        int m = snprintf(pkgs + used, cap - used, "%s%s", k ? "," : "", order[k]);
        if (m < 0 || (size_t)m >= cap - used)
            return GIII_ERR_NO_SPACE;
        used += (size_t)m;
    }
    return GIII_OK;
}

int giii_widgets_pos(const giii_widgets_t *w, giii_ext_handle_t h)
{
    for (uint8_t i = 0; i < w->n; i++)
        if (memcmp(&w->slot[i].h, &h, sizeof(h)) == 0)
            return i;
    return -1;
}

void giii_widgets_visible(giii_widgets_t *w, bool on, int64_t now_us)
{
    if (w->visible == on) {
        return;
    }
    w->visible = on;
    for (uint8_t i = 0; i < w->n; i++) {
        giii_widget_slot_t *s = &w->slot[i];
        if (s->owner == 0 || w->ops.post == NULL) {
            continue;
        }
        /* off screen: no frames and no ticks; the app may keep its state */
        (void)w->ops.post(w->ops.ctx, s->owner, on ? GIII_EVT_RESUME : GIII_EVT_SUSPEND, 0, 0);
        s->suspended = !on;
        s->next_tick = now_us;
    }
}

static void start_slot(giii_widgets_t *w, giii_widget_slot_t *s, const giii_ext_t *e,
                       int64_t now_us)
{
    if (s->px == NULL) {
        s->w = (int16_t)(e->w * GIII_WIDGET_CELL_W);
        s->hgt = (int16_t)(e->h * GIII_WIDGET_CELL_H);
        s->px = calloc((size_t)s->w * (size_t)s->hgt, sizeof(uint16_t));
        if (s->px == NULL) {
            giii_ext_failed(w->reg, s->h, "no memory for its surface");
            s->retry_at = now_us + RETRY_US;
            return;
        }
    }
    uint32_t owner = 0;
    if (w->ops.start == NULL ||
        w->ops.start(w->ops.ctx, s->h, s->px, s->w, s->hgt, &owner) != GIII_OK || owner == 0) {
        giii_ext_failed(w->reg, s->h, "did not start");
        s->retry_at = now_us + RETRY_US;
        return;
    }
    s->owner = owner;
    s->next_tick = now_us;
    s->suspended = false;
}

void giii_widgets_tick(giii_widgets_t *w, int64_t now_us)
{
    if (w->reg_gen != w->reg->generation) {
        /* an update, removal or the owner's choice changed: no stale widget stays */
        uint8_t n = 0;
        const char *keys[GIII_WIDGETS_MAX];
        char buf[GIII_WIDGETS_MAX][100];
        for (uint8_t i = 0; i < w->n; i++) {
            const giii_ext_t *e = giii_ext_get(w->reg, w->slot[i].h);
            if (e != NULL && !e->disabled) {
                (void)snprintf(buf[n], sizeof(buf[n]), "%.64s/%.32s", e->pkg, e->id);
                keys[n] = buf[n];
                n++;
            }
        }
        giii_widgets_set(w, keys, n);
    }
    for (uint8_t i = 0; i < w->n; i++) {
        giii_widget_slot_t *s = &w->slot[i];
        const giii_ext_t *e = giii_ext_get(w->reg, s->h);
        if (e == NULL || e->disabled) {
            stop_slot(w, s);
            continue;
        }
        char why[96] = "";
        if (s->owner != 0 && w->ops.alive != NULL &&
            !w->ops.alive(w->ops.ctx, s->owner, why, sizeof(why))) {
            s->owner = 0; /* crashed, over budget or exited: try again later, then give up */
            giii_ext_failed(w->reg, s->h, why[0] ? why : "stopped");
            s->retry_at = now_us + RETRY_US;
            continue;
        }
        if (!w->visible) {
            continue; /* not on screen: not started, no ticks */
        }
        if (s->owner == 0) {
            if (now_us >= s->retry_at) {
                start_slot(w, s, e, now_us);
            }
            continue;
        }
        if (now_us >= s->next_tick && w->ops.post != NULL) {
            int64_t period = 1000000 / (e->fps ? e->fps : 1);
            if (w->ops.post(w->ops.ctx, s->owner, GIII_EVT_TICK, 0, 0) != GIII_OK) {
                w->dropped_events++; /* its queue is full: it is behind, do not pile up */
            }
            s->next_tick = now_us + period;
        }
    }
}

giii_err_t giii_widgets_tap(giii_widgets_t *w, uint8_t i, int16_t x, int16_t y)
{
    if (i >= w->n || w->slot[i].owner == 0 || w->ops.post == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_widget_slot_t *s = &w->slot[i];
    if (x < 0 || y < 0 || x >= s->w || y >= s->hgt) {
        return GIII_ERR_INVALID_ARG;
    }
    /* the same encoding apps get for touch (#13): kind | phase << 8, x | y << 16 */
    giii_err_t e = w->ops.post(w->ops.ctx, s->owner, GIII_EVT_INPUT,
                               (int32_t)(GIII_IN_TOUCH | GIII_PH_DOWN << 8),
                               (int32_t)((uint32_t)x | (uint32_t)y << 16));
    return e != GIII_OK ? e
                        : w->ops.post(w->ops.ctx, s->owner, GIII_EVT_INPUT,
                                      (int32_t)(GIII_IN_TOUCH | GIII_PH_UP << 8),
                                      (int32_t)((uint32_t)x | (uint32_t)y << 16));
}
