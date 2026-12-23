/* Imports printf, which the native ABI does not export. */
#include <stdio.h>

#include "giii_native.h"

GIII_NATIVE_ABI_NOTE(0);

static int32_t on_event(const giii_native_event_t *ev)
{
    printf("event %u\n", (unsigned)ev->type);
    return 0;
}

static const giii_native_app_t s_app = {.on_event = on_event};

__attribute__((visibility("default"))) const giii_native_app_t *giii_native_main(void)
{
    return &s_app;
}
