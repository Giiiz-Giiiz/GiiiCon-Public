/* No .giii.abi note: not built with the SDK macro. */
#include "giii_native.h"

static int32_t on_event(const giii_native_event_t *ev)
{
    (void)ev;
    return 0;
}

static const giii_native_app_t s_app = {.on_event = on_event};

__attribute__((visibility("default"))) const giii_native_app_t *giii_native_main(void)
{
    return &s_app;
}
