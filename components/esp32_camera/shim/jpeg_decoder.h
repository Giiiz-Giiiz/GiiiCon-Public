/*
 * Shim for esp_jpeg's jpeg_decoder.h: esp_camera.h includes img_converters.h,
 * which only needs the scale type below. GiiiCon does not build the esp32-camera
 * converters or esp_jpeg (the GC0308 has no JPEG output; compression is an
 * explicit, separate provider, #15), so the real component is not a dependency.
 */
#pragma once

typedef enum {
    JPEG_IMAGE_SCALE_0 = 0,
    JPEG_IMAGE_SCALE_1_2,
    JPEG_IMAGE_SCALE_1_4,
    JPEG_IMAGE_SCALE_1_8,
} esp_jpeg_image_scale_t;
