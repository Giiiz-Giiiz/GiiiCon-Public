#include "giii/gfx/compositor.h"

#include <string.h>

giii_err_t giii_comp_init(giii_comp_t *c, giii_display_t *d, uint16_t *band, int16_t band_lines)
{
    if (c == NULL || d == NULL || band == NULL || band_lines <= 0 || d->w <= 0 || d->h <= 0) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(c, 0, sizeof(*c));
    c->disp = d;
    c->band = band;
    c->band_lines = band_lines;
    c->next_id = 1;
    giii_comp_damage_screen(c, (giii_rect_t){0, 0, d->w, d->h});
    return GIII_OK;
}

void giii_comp_damage_screen(giii_comp_t *c, giii_rect_t r)
{
    giii_rect_t s;
    if (!giii_rect_intersect(r, (giii_rect_t){0, 0, c->disp->w, c->disp->h}, &s)) {
        return;
    }
    /* Merge with an overlapping or touching region first. */
    for (uint8_t i = 0; i < c->ndirty; i++) {
        giii_rect_t grown = {(int16_t)(c->dirty[i].x - 1), (int16_t)(c->dirty[i].y - 1),
                             (int16_t)(c->dirty[i].w + 2), (int16_t)(c->dirty[i].h + 2)};
        giii_rect_t tmp;
        if (giii_rect_intersect(grown, s, &tmp)) {
            c->dirty[i] = giii_rect_union(c->dirty[i], s);
            return;
        }
    }
    if (c->ndirty == GIII_COMP_MAX_DIRTY) {
        /* Too many fragments: one bounding box is cheaper than tracking them all. */
        giii_rect_t all = s;
        for (uint8_t i = 0; i < c->ndirty; i++) {
            all = giii_rect_union(all, c->dirty[i]);
        }
        c->dirty[0] = all;
        c->ndirty = 1;
        return;
    }
    c->dirty[c->ndirty++] = s;
}

static giii_layer_t *find(giii_comp_t *c, giii_owner_t owner, uint16_t id)
{
    for (int i = 0; i < GIII_COMP_MAX_LAYERS; i++) {
        giii_layer_t *l = &c->layers[i];
        if (l->used && l->id == id && (owner == GIII_OWNER_OS || l->owner == owner)) {
            return l;
        }
    }
    return NULL;
}

static giii_rect_t screen_rect(const giii_layer_t *l)
{
    return (giii_rect_t){l->x, l->y, l->canvas.w, l->canvas.h};
}

giii_err_t giii_comp_add(giii_comp_t *c, giii_owner_t owner, giii_layer_class_t cls,
                         const giii_canvas_t *canvas, int16_t x, int16_t y, int8_t z, int32_t key,
                         uint16_t *id)
{
    if (canvas == NULL || id == NULL || (unsigned)cls > GIII_LAYER_SYSTEM) {
        return GIII_ERR_INVALID_ARG;
    }
    if (cls == GIII_LAYER_SYSTEM && owner != GIII_OWNER_OS) {
        return GIII_ERR_DENIED;
    }
    for (int i = 0; i < GIII_COMP_MAX_LAYERS; i++) {
        giii_layer_t *l = &c->layers[i];
        if (l->used) {
            continue;
        }
        memset(l, 0, sizeof(*l));
        l->used = true;
        l->visible = true;
        l->cls = (uint8_t)cls;
        l->z = z;
        l->owner = owner;
        l->x = x;
        l->y = y;
        l->key = key;
        l->canvas = *canvas;
        l->id = c->next_id++;
        if (c->next_id == 0) {
            c->next_id = 1;
        }
        *id = l->id;
        giii_comp_damage_screen(c, screen_rect(l));
        return GIII_OK;
    }
    return GIII_ERR_NO_MEM;
}

giii_err_t giii_comp_remove(giii_comp_t *c, giii_owner_t owner, uint16_t id)
{
    giii_layer_t *l = find(c, owner, id);
    if (l == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_comp_damage_screen(c, screen_rect(l));
    memset(l, 0, sizeof(*l));
    return GIII_OK;
}

size_t giii_comp_remove_owner(giii_comp_t *c, giii_owner_t owner)
{
    size_t n = 0;
    for (int i = 0; i < GIII_COMP_MAX_LAYERS; i++) {
        giii_layer_t *l = &c->layers[i];
        if (l->used && l->owner == owner) {
            giii_comp_damage_screen(c, screen_rect(l)); /* no ghost image left behind */
            memset(l, 0, sizeof(*l));
            n++;
        }
    }
    return n;
}

giii_err_t giii_comp_show(giii_comp_t *c, giii_owner_t owner, uint16_t id, bool visible)
{
    giii_layer_t *l = find(c, owner, id);
    if (l == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (l->visible != visible) {
        l->visible = visible;
        giii_comp_damage_screen(c, screen_rect(l));
    }
    return GIII_OK;
}

giii_err_t giii_comp_damage(giii_comp_t *c, giii_owner_t owner, uint16_t id, giii_rect_t r)
{
    giii_layer_t *l = find(c, owner, id);
    if (l == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_rect_t in;
    if (!giii_rect_intersect(r, (giii_rect_t){0, 0, l->canvas.w, l->canvas.h}, &in)) {
        return GIII_OK;
    }
    giii_comp_damage_screen(
        c, (giii_rect_t){(int16_t)(in.x + l->x), (int16_t)(in.y + l->y), in.w, in.h});
    return GIII_OK;
}

/* Layers in drawing order: class first (SYSTEM always last), then z, then age. */
static int order(giii_comp_t *c, giii_layer_t **out)
{
    int n = 0;
    for (int i = 0; i < GIII_COMP_MAX_LAYERS; i++) {
        if (c->layers[i].used && c->layers[i].visible) {
            out[n++] = &c->layers[i];
        }
    }
    for (int i = 1; i < n; i++) {
        for (int j = i; j > 0; j--) {
            giii_layer_t *a = out[j - 1], *b = out[j];
            int ka = a->cls * 256 + a->z, kb = b->cls * 256 + b->z;
            if (ka > kb || (ka == kb && a->id > b->id)) {
                out[j - 1] = b;
                out[j] = a;
            } else {
                break;
            }
        }
    }
    return n;
}

uint32_t giii_comp_compose(giii_comp_t *c)
{
    giii_layer_t *ls[GIII_COMP_MAX_LAYERS];
    int n = order(c, ls);
    uint32_t sent = 0;
    for (uint8_t d = 0; d < c->ndirty; d++) {
        giii_rect_t r = c->dirty[d];
        int max_lines = c->band_lines;
        /* A band is r.w wide; fit as many full rows as the buffer holds. */
        int rows_per_band = (int)((size_t)c->band_lines * (size_t)c->disp->w / (size_t)r.w);
        if (rows_per_band > max_lines * 4) {
            rows_per_band = max_lines * 4;
        }
        if (rows_per_band < 1) {
            rows_per_band = 1;
        }
        for (int y = r.y; y < r.y + r.h; y += rows_per_band) {
            int h = r.y + r.h - y < rows_per_band ? r.y + r.h - y : rows_per_band;
            giii_canvas_t band;
            giii_canvas_init(&band, c->band, r.w, (int16_t)h, r.w);
            giii_fill(&band, c->background);
            giii_rect_t area = {r.x, (int16_t)y, r.w, (int16_t)h};
            for (int i = 0; i < n; i++) {
                giii_layer_t *l = ls[i];
                giii_rect_t ov;
                if (!giii_rect_intersect(area, screen_rect(l), &ov)) {
                    continue;
                }
                giii_rect_t src = {(int16_t)(ov.x - l->x), (int16_t)(ov.y - l->y), ov.w, ov.h};
                giii_blit(&band, ov.x - area.x, ov.y - area.y, &l->canvas, src, l->key);
            }
            if (c->disp->flush(c->disp->ctx, area, c->band) != GIII_OK) {
                c->stats.flush_errors++;
            }
            c->stats.flushes++;
            sent += (uint32_t)(area.w * area.h);
        }
    }
    if (c->ndirty > 0) {
        c->stats.frames++;
    }
    c->stats.pixels_flushed += sent;
    c->ndirty = 0;
    return sent;
}
