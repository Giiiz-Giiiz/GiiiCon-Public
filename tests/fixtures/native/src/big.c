/* 300 KB of .bss: more than the 256 KB data limit. */
#include "giii_native.h"

GIII_NATIVE_ABI_NOTE(0);

static uint8_t s_big[300 * 1024];

static int32_t on_event(const giii_native_event_t *ev)
{
    s_big[ev->type % sizeof(s_big)]++;
    return 0;
}

static const giii_native_app_t s_app = {.on_event = on_event};

__attribute__((visibility("default"))) const giii_native_app_t *giii_native_main(void)
{
    return &s_app;
}
