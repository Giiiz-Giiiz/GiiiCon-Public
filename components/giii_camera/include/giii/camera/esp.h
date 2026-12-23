/*
 * GC0308 backend over esp32-camera (device only, not verified on hardware).
 * A capture task takes frames from the driver and hands them to the OS task
 * through a queue (giii_camera_esp_poll); frames go back to the driver when
 * the app releases them or their deadline passes.
 */
#pragma once

#include "giii/camera/camera.h"

#ifdef __cplusplus
extern "C" {
#endif

giii_err_t giii_camera_esp_backend(giii_cam_backend_t *out);
/* Delivers queued frames to the service. Call from the OS task. */
void giii_camera_esp_poll(giii_camera_t *c, int64_t now_us);

#ifdef __cplusplus
}
#endif
