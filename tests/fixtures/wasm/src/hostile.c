/* One module, many misbehaviours selected by the event's `a` (#9 tests). */
#include "giii_wasm.h"

static uint16_t px[16];
static uint8_t cmds[16];

static int32_t deep(int32_t n)
{
    volatile int32_t pad[16];
    pad[n & 15] = n;
    return deep(n + 1) + pad[0];
}

int32_t giii_start(void)
{
    return 0;
}

int32_t giii_event(int32_t type, int32_t a, int32_t b, int32_t handle, int64_t t_us)
{
    (void)handle;
    (void)t_us;
    if (type != 128) {
        return 0;
    }
    switch (a) {
    case 1: /* infinite loop */
        for (volatile int i = 0;; i++) {
        }
    case 2: /* unbounded recursion */
        return deep(b);
    case 3: { /* huge grow: must fail softly (-1), the app keeps running */
        int32_t r = __builtin_wasm_memory_grow(0, 4096);
        giii_log(1, r < 0 ? "grow refused" : "grow allowed");
        return 0;
    }
    case 4: /* pointer far outside linear memory */
        giii_log_raw(1, (const char *)0xFFFFFF00u, 64);
        return 0;
    case 5: /* length overflowing the end of memory */
        giii_gfx_submit(cmds, 0x7FFFFFFFu, 0, 0);
        return 0;
    case 6: { /* fake and freed handles are errors, not crashes */
        int32_t s = giii_sprite_create(4, 4, px, sizeof(px));
        int32_t fake = giii_sprite_destroy(0x12345);
        int32_t d1 = giii_sprite_destroy(s);
        int32_t d2 = giii_sprite_destroy(s);
        giii_batch_t bt = {cmds, 0, sizeof(cmds)};
        giii_clear(&bt, 0);
        int32_t use = giii_submit(&bt, &s, 1);
        int32_t pcmf = giii_pcm_write(s, 0, 0); /* a sprite handle is not a PCM handle */
        giii_log(1, (s > 0 && fake < 0 && d1 == 0 && d2 < 0 && use < 0 && pcmf < 0)
                        ? "handles ok"
                        : "handles BAD");
        return 0;
    }
    case 7: /* oversized sprite and lying length */
        giii_log(1, (giii_sprite_create(1000, 1000, px, 2000000) < 0 &&
                     giii_sprite_create(4, 4, px, 8) < 0)
                        ? "sizes ok"
                        : "sizes BAD");
        return 0;
    case 8:
        giii_exit(3);
        return 0;
    case 9: /* lots of memory through sprites: the budget, not the OS, says no */
        for (int i = 0; i < 64; i++) {
            static uint16_t big[256 * 256];
            if (giii_sprite_create(256, 256, big, sizeof(big)) < 0) {
                giii_log(1, "budget ok");
                return 0;
            }
        }
        giii_log(1, "budget BAD");
        return 0;
    default:
        return 0;
    }
}
