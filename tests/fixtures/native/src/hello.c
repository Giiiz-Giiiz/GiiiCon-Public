/* A small native app: draws straight into its surface, plays a tone, counts input. */
#include <stdio.h>
#include <string.h>

#include "giii_native.h"

GIII_NATIVE_ABI_NOTE(0);

static int32_t s_pcm = -1;
static int32_t s_inputs;
static int16_t s_tone[256];
static char s_line[64];

static void draw(void)
{
    uint16_t *px;
    int32_t stride;
    if (giii_gfx_surface(&px, &stride) < 0) {
        return;
    }
    for (int32_t y = 0; y < 240; y++) {
        for (int32_t x = 0; x < 320; x++) {
            px[y * stride + x] = (uint16_t)(((x >> 3) << 11) | ((y >> 2) << 5) | (s_inputs & 31));
        }
    }
    giii_gfx_present(0, 0, 320, 240);
}

static int32_t on_event(const giii_native_event_t *ev)
{
    if (ev->type == GIII_NEV_START) {
        s_pcm = giii_pcm_open(16000, 1);
        for (int i = 0; i < 256; i++) {
            s_tone[i] = (int16_t)((i & 32) ? 8000 : -8000);
        }
        int n = snprintf(s_line, sizeof(s_line), "native hello, ABI %ld", (long)giii_abi_version());
        giii_log(1, s_line, (uint32_t)n);
        draw();
    } else if (ev->type == GIII_NEV_INPUT) {
        s_inputs++;
        if (s_pcm >= 0) {
            giii_pcm_write(s_pcm, s_tone, 256);
        }
        draw();
    } else if (ev->type == GIII_NEV_STOP) {
        int n = snprintf(s_line, sizeof(s_line), "native bye after %ld inputs", (long)s_inputs);
        giii_log(1, s_line, (uint32_t)n);
    }
    return 0;
}

static const giii_native_app_t s_app = {.on_event = on_event};

__attribute__((visibility("default"))) const giii_native_app_t *giii_native_main(void)
{
    return &s_app;
}
