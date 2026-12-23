#include "giii_wasm.h"

static uint8_t commands[128];

static void draw(void)
{
    giii_batch_t batch = {commands, 0, sizeof(commands)};
    giii_clear(&batch, giii_rgb(20, 40, 80));
    giii_text(&batch, 12, 12, 296, 40, 0xffff, "Hello GiiiCon");
    giii_submit(&batch, 0, 0);
}

int32_t giii_start(void)
{
    giii_log(1, "Hello GiiiCon");
    draw();
    return 0;
}

int32_t giii_event(int32_t kind, int32_t a, int32_t b, int32_t h, int64_t t)
{
    (void)a;
    (void)b;
    (void)h;
    (void)t;
    if (kind == GIII_EV_TICK) {
        draw();
    }
    return 0;
}
