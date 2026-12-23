/* Opens the camera, copies part of a frame, and exits without closing it (#9 tests). */
#include "giii_wasm.h"

static uint8_t pix[64];

int32_t giii_start(void)
{
    int32_t cam = giii_cam_open(160, 120, 2 /* GRAY8 */, 15);
    if (cam < 0) {
        giii_log(3, "no camera");
        return 0;
    }
    giii_cam_copy_t req = {0, 0, 8, 8, 2, (uint32_t)(uintptr_t)pix, sizeof(pix)};
    int32_t n = giii_cam_copy(cam, 1, &req);
    giii_log(1, (n == 64 && pix[0] == 7) ? "frame ok" : "frame BAD");
    return 0; /* keeps running with the camera open; the OS closes it at exit */
}

int32_t giii_event(int32_t type, int32_t a, int32_t b, int32_t handle, int64_t t_us)
{
    (void)a;
    (void)b;
    (void)handle;
    (void)t_us;
    return type == 128 ? 1 : 0; /* 128: report a fatal error -> the OS fails the app */
}
