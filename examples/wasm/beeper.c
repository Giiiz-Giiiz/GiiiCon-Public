/*
 * Sensor + audio sample (#9): a short tone on every shake. Without the IMU it falls
 * back to the touch screen (feature discovery), without a speaker it only draws.
 */
#include "giii_wasm.h"

static int32_t pcm = -1;
static int16_t tone[256];
static uint8_t cmds[256];
static uint32_t beeps;

static void beep(void)
{
    beeps++;
    if (pcm >= 0) {
        giii_pcm_write(pcm, tone, 256);
    }
    giii_batch_t b = {cmds, 0, sizeof(cmds)};
    giii_clear(&b, (beeps & 1) ? giii_rgb(0, 120, 60) : giii_rgb(0, 40, 20));
    giii_text(&b, 10, 10, 300, 40, 0xFFFF, "beep");
    giii_submit(&b, 0, 0);
}

int32_t giii_start(void)
{
    for (int i = 0; i < 256; i++) {
        tone[i] = (int16_t)(((i / 8) & 1) ? 8000 : -8000); /* ~1 kHz square at 16 kHz */
    }
    if (giii_feature("speaker") == 0) {
        pcm = giii_pcm_open(16000, 1);
    }
    giii_log(1, giii_feature("imu.accel") == 0 ? "shake to beep" : "tap to beep");
    return 0;
}

int32_t giii_event(int32_t type, int32_t a, int32_t b, int32_t handle, int64_t t_us)
{
    (void)b;
    (void)handle;
    (void)t_us;
    if (type == GIII_EV_SENSOR && a == 1 /* shake */) {
        beep();
    } else if (type == GIII_EV_INPUT && (a & 0xFF) == 3 && ((a >> 8) & 0xFF) == 1) {
        beep();
    } else if (type == GIII_EV_STOP && pcm >= 0) {
        giii_pcm_close(pcm);
    }
    return 0;
}
