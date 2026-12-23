/* A global constructor (.init_array): the loader would never run it. */
#include "giii_native.h"

GIII_NATIVE_ABI_NOTE(0);

static int32_t s_ready;

__attribute__((constructor)) static void init(void)
{
    s_ready = 1;
}

static int32_t on_event(const giii_native_event_t *ev)
{
    (void)ev;
    return s_ready ? 0 : 1;
}

static const giii_native_app_t s_app = {.on_event = on_event};

__attribute__((visibility("default"))) const giii_native_app_t *giii_native_main(void)
{
    return &s_app;
}
