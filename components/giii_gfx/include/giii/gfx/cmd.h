/*
 * Drawing command batches (#12, used by the WASM/Lua bindings in #9/#10).
 *
 * A VM app submits one buffer of commands per frame instead of thousands of
 * per-pixel host calls. The buffer is untrusted: every command is length- and
 * range-checked, sprites are referenced by index into a table the host built
 * from the app's own handles, and a malformed command stops the batch with an
 * error (nothing after it is drawn) instead of reading outside the buffer.
 *
 * Encoding (little-endian), one byte opcode then fixed fields:
 *   0x01 CLEAR      u16 color
 *   0x02 FILL_RECT  i16 x, y, w, h; u16 color
 *   0x03 RECT       i16 x, y, w, h; u16 color
 *   0x04 LINE       i16 x0, y0, x1, y1; u16 color
 *   0x05 TEXT       i16 x, y, w, h; u16 color; u8 flags (1 = wrap); u16 len; len bytes UTF-8
 *   0x06 BLIT       u8 sprite; i16 dx, dy; i16 sx, sy, sw, sh; i32 key (-1 = opaque)
 *   0x07 CLIP       i16 x, y, w, h (w < 0 resets)
 */
#pragma once

#include "giii/gfx/canvas.h"
#include "giii/gfx/font.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_CMD_MAX_PER_BATCH 4096

typedef struct {
    const giii_canvas_t *sprites; /* the app's own sprite canvases */
    uint8_t sprite_count;
    const giii_font_t *font;
} giii_cmd_ctx_t;

typedef struct {
    uint32_t executed;
    uint32_t bytes;
    giii_rect_t damage; /* union of everything drawn, for giii_comp_damage */
} giii_cmd_result_t;

giii_err_t giii_cmd_exec(giii_canvas_t *dst, const giii_cmd_ctx_t *ctx, const uint8_t *buf,
                         size_t len, giii_cmd_result_t *res);

#ifdef __cplusplus
}
#endif
