/*
 * Uncompressed Windows BMP to RGB565 (#23: theme wallpapers and icons). Strict: every
 * size and offset is checked against the file; 16-bit (RGB555 / BI_BITFIELDS RGB565),
 * 24-bit and 32-bit, bottom-up or top-down. Anything else is refused with a reason.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_BMP_MAX_SIDE 1024

/* Width and height without decoding. */
giii_err_t giii_bmp_size(const uint8_t *data, size_t len, int16_t *w, int16_t *h, char *why,
                         size_t why_len);
/* Decodes into px (w * h pixels, row-major, top row first); cap_px must be >= w * h. */
giii_err_t giii_bmp_decode(const uint8_t *data, size_t len, uint16_t *px, size_t cap_px, int16_t *w,
                           int16_t *h, char *why, size_t why_len);

#ifdef __cplusplus
}
#endif
