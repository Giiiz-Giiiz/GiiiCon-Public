/*
 * Display compositor (#12).
 *
 * Layers (app canvases, widgets, OS overlays) are composed into a small band
 * buffer and flushed to the display only where something changed (dirty
 * rectangles), so no app is forced into full-screen redraws or a fixed frame
 * rate. Apps can draw into their own layers but never read the screen or
 * other layers. The SYSTEM class (HOME, permission prompts, privacy indicator)
 * is always above every app layer and only the OS can create it.
 */
#pragma once

#include "giii/core/types.h"
#include "giii/gfx/canvas.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_COMP_MAX_LAYERS 12
#define GIII_COMP_MAX_DIRTY 8

typedef enum {
    GIII_LAYER_APP = 0,
    GIII_LAYER_WIDGET = 1,
    GIII_LAYER_SYSTEM = 2,
} giii_layer_class_t;

typedef struct giii_display {
    int16_t w, h;
    /* Sends r (w*h pixels, row-major, native RGB565) to the panel. May block until done. */
    giii_err_t (*flush)(void *ctx, giii_rect_t r, const uint16_t *px);
    void *ctx;
} giii_display_t;

typedef struct {
    bool used;
    bool visible;
    uint8_t cls;
    int8_t z;
    giii_owner_t owner;
    int16_t x, y;
    int32_t key; /* transparent colour, or -1 for opaque */
    giii_canvas_t canvas;
    uint16_t id;
} giii_layer_t;

typedef struct {
    uint32_t frames;
    uint64_t pixels_flushed;
    uint32_t flushes;
    uint32_t flush_errors;
} giii_comp_stats_t;

typedef struct {
    giii_display_t *disp;
    giii_layer_t layers[GIII_COMP_MAX_LAYERS];
    uint16_t next_id;
    giii_rect_t dirty[GIII_COMP_MAX_DIRTY];
    uint8_t ndirty;
    uint16_t *band;
    int16_t band_lines;
    giii_color_t background;
    giii_comp_stats_t stats;
} giii_comp_t;

giii_err_t giii_comp_init(giii_comp_t *c, giii_display_t *d, uint16_t *band, int16_t band_lines);
/* Only GIII_OWNER_OS may add SYSTEM layers. Returns a layer id (> 0). */
giii_err_t giii_comp_add(giii_comp_t *c, giii_owner_t owner, giii_layer_class_t cls,
                         const giii_canvas_t *canvas, int16_t x, int16_t y, int8_t z, int32_t key,
                         uint16_t *id);
giii_err_t giii_comp_remove(giii_comp_t *c, giii_owner_t owner, uint16_t id);
/* Removes every layer of an owner (app exit) and repaints what they covered. */
size_t giii_comp_remove_owner(giii_comp_t *c, giii_owner_t owner);
giii_err_t giii_comp_show(giii_comp_t *c, giii_owner_t owner, uint16_t id, bool visible);
/* The owner changed `r` (layer coordinates) of its canvas. */
giii_err_t giii_comp_damage(giii_comp_t *c, giii_owner_t owner, uint16_t id, giii_rect_t r);
void giii_comp_damage_screen(giii_comp_t *c, giii_rect_t r);
/* Composes and flushes every dirty region. Returns the number of pixels sent. */
uint32_t giii_comp_compose(giii_comp_t *c);

#ifdef __cplusplus
}
#endif
