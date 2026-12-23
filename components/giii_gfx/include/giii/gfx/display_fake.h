/* Host display backend: a framebuffer the tests (and the PC simulator, #27) can inspect. */
#pragma once

#include "giii/gfx/compositor.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    giii_display_t disp;
    uint16_t *fb;
    uint32_t flushes;
    uint64_t pixels;
    giii_rect_t last;
} giii_display_fake_t;

giii_err_t giii_display_fake_init(giii_display_fake_t *f, uint16_t *fb, int16_t w, int16_t h);
/* Writes the framebuffer as a binary PPM (P6). */
giii_err_t giii_display_fake_ppm(const giii_display_fake_t *f, const char *path);

#ifdef __cplusplus
}
#endif
