/*
 * GiiiCon native app template (#11): draws straight into its surface, plays a tone on a
 * tap and tilts a marker with the accelerometer, using only the public C services.
 * Copy this folder, change manifest.json and build with `make`.
 */
#include <stdio.h>
#include <string.h>

#include "giii_native.h"

#ifndef GIII_NATIVE_HOST
GIII_NATIVE_ABI_NOTE(0);
#endif /* 1 when the app uses the expert API (GIII_NATIVE_EXPERT) */

static int32_t s_pcm = -1, s_accel = -1;
static int16_t s_beep[800];
static float s_x = 160, s_y = 120;

static void draw(void)
{
    uint16_t *px;
    int32_t stride;
    if (giii_gfx_surface(&px, &stride) != 0) {
        return; /* no display: keep running without drawing */
    }
    for (int32_t y = 0; y < 240; y++) {
        for (int32_t x = 0; x < 320; x++) {
            int32_t dx = x - (int32_t)s_x, dy = y - (int32_t)s_y;
            px[y * stride + x] = dx * dx + dy * dy < 100 ? 0xFFE0 : (uint16_t)(0x0841 * (y >> 4));
        }
    }
    giii_gfx_present(0, 0, 320, 240);
}

static int32_t on_event(const giii_native_event_t *ev)
{
    switch (ev->type) {
    case GIII_NEV_START: {
        s_pcm = giii_pcm_open(16000, 1);
        s_accel = giii_sensor_open("accel", 50);
        for (int i = 0; i < 800; i++) {
            s_beep[i] = (int16_t)((i / 10) % 2 ? 6000 : -6000);
        }
        char line[64];
        int n = snprintf(line, sizeof(line), "template started (pcm %ld, accel %ld)", (long)s_pcm,
                         (long)s_accel);
        giii_log(1, line, (uint32_t)n);
        draw();
        break;
    }
    case GIII_NEV_TICK: {
        giii_native_sample_t s;
        if (s_accel >= 0 && giii_sensor_read(s_accel, &s) == 0) {
            s_x -= s.v[0];
            s_y += s.v[1];
            s_x = s_x < 10 ? 10 : s_x > 310 ? 310 : s_x;
            s_y = s_y < 10 ? 10 : s_y > 230 ? 230 : s_y;
            draw();
        }
        break;
    }
    case GIII_NEV_INPUT:
        if (s_pcm >= 0) {
            giii_pcm_write(s_pcm, s_beep, 800);
        }
        break;
    default:
        break;
    }
    return 0; /* non-zero stops the app as failed */
}

static const giii_native_app_t s_app = {.on_event = on_event};

__attribute__((visibility("default"))) const giii_native_app_t *giii_native_main(void)
{
    return &s_app; /* no global constructors run: initialise here or in START */
}
