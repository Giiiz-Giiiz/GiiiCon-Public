/* Uses the expert API: a task and a provider. Built with and without the expert note. */
#define GIII_NATIVE_EXPERT
#include "giii_native.h"

#ifndef NO_EXPERT_NOTE
GIII_NATIVE_ABI_NOTE(1);
#else
GIII_NATIVE_ABI_NOTE(0);
#endif

static volatile int32_t s_spins;

static void worker(void *arg)
{
    (void)arg;
    while (!giii_task_should_stop()) {
        s_spins++;
    }
}

static int32_t on_event(const giii_native_event_t *ev)
{
    if (ev->type == GIII_NEV_START) {
        return giii_task_create(worker, 0, 4096, 2) < 0;
    }
    return 0;
}

static const giii_native_app_t s_app = {.on_event = on_event};

__attribute__((visibility("default"))) const giii_native_app_t *giii_native_main(void)
{
    return &s_app;
}
