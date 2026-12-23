/*
 * WASM app runtime ("wasm", #9) on WAMR's fast interpreter.
 *
 * - One module instance, linear memory, exec env, handle table and memory
 *   budget per app. Every byte WAMR allocates for an app (module, instance,
 *   linear memory, memory.grow) is charged to that app's supervisor budget, so
 *   a huge grow fails inside the app instead of starving the OS.
 * - Before anything runs: module size, imports (only "giii" functions with the
 *   exact signatures below; no memory / table / global imports, no WASI),
 *   exports ("memory" and "giii_event"), and everything WAMR's loader rejects
 *   (unsupported opcodes such as SIMD or threads).
 * - Every host call checks offsets and lengths against linear memory (with
 *   overflow), handle type, owner and generation. A bad pointer traps the app;
 *   a bad handle is an error code.
 * - Each event runs with an instruction budget (WAMR instruction metering). An
 *   app that does not return within it (infinite loop) traps and is failed by
 *   the supervisor, which brings the shell back. Recursion is bounded by the
 *   WASM stack size. Host calls are bounded (no blocking host call exists).
 *
 * ABI v1 (import module "giii"), i32 unless noted, errors are negative giii_err_t:
 *   abi_version() -> 1             log(level, ptr, len)         time_us() -> i64
 *   feature(ptr, len) -> status    exit(code)
 *   gfx_size(which) -> px          gfx_submit(cmds, len, sprites, n) -> executed
 *   sprite_create(w, h, rgb565, len) -> handle      sprite_destroy(h)
 *   pcm_open(rate, channels) -> handle   pcm_write(h, ptr, frames) -> accepted   pcm_close(h)
 *   cam_open(w, h, fmt, fps) -> handle   cam_copy(h, frame, req) -> bytes
 *   cam_release(h, frame)                cam_close(h)
 *     req: 7 x u32 {x, y, w, h, fmt, dst, cap}
 * Exports: memory, giii_event(type, a, b, handle, t_us: i64) -> i32 (non-zero = fault),
 *          optional giii_start() -> i32 (exit code request, 0 = keep running).
 *
 * Not verified on hardware; timing and SLO numbers come from #2.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/camera/camera.h"
#include "giii/core/supervisor.h"
#include "giii/gfx/cmd.h"
#include "giii/net/app.h"
#include "giii/sensor/sensor.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_WASM_ABI 1
#define GIII_WASM_MAX_SPRITES 16

/* What the host functions reach. NULL members: that capability is absent (feature()
 * reports it as unsupported and the call returns GIII_ERR_UNSUPPORTED). */
typedef struct {
    giii_feature_status_t (*feature)(void *ctx, giii_owner_t o, const char *name);
    void (*log)(void *ctx, giii_owner_t o, int level, const char *msg, size_t len);
    giii_canvas_t *(*surface)(void *ctx, giii_owner_t o);
    void (*present)(void *ctx, giii_owner_t o, giii_rect_t damage);
    const giii_font_t *font;
    giii_err_t (*pcm_open)(void *ctx, giii_owner_t o, uint32_t rate, uint8_t ch, void **stream);
    giii_err_t (*pcm_write)(void *ctx, void *stream, const int16_t *pcm, uint32_t frames,
                            uint32_t *accepted);
    void (*pcm_close)(void *ctx, void *stream);
    giii_err_t (*cam_open)(void *ctx, giii_owner_t o, const giii_cam_mode_t *m);
    giii_err_t (*cam_copy)(void *ctx, giii_owner_t o, uint16_t frame, const giii_img_rect_t *r,
                           uint8_t fmt, uint8_t *dst, size_t cap, size_t *len);
    giii_err_t (*cam_release)(void *ctx, giii_owner_t o, uint16_t frame);
    void (*cam_close)(void *ctx, giii_owner_t o);
    /* the app's own save slots; the OS picks the directory from the owner (#7) */
    giii_err_t (*save_read)(void *ctx, giii_owner_t o, const char *slot, void *buf, size_t cap,
                            size_t *len);
    giii_err_t (*save_write)(void *ctx, giii_owner_t o, const char *slot, const void *buf,
                             size_t len);
    giii_err_t (*save_remove)(void *ctx, giii_owner_t o, const char *slot);
    /* sensors (#18): a subscription and its latest sample */
    giii_err_t (*sensor_open)(void *ctx, giii_owner_t o, uint8_t sensor, uint16_t hz,
                              uint16_t *sub);
    giii_err_t (*sensor_read)(void *ctx, giii_owner_t o, uint16_t sub, giii_sensor_sample_t *out);
    void (*sensor_close)(void *ctx, giii_owner_t o, uint16_t sub);
    /* microphone (#14): mode is GIII_CAPTURE_MIC1 / MIC2 / BOTH / MONO */
    giii_err_t (*mic_open)(void *ctx, giii_owner_t o, uint32_t rate, uint8_t mode, void **stream);
    giii_err_t (*mic_read)(void *ctx, void *stream, int16_t *pcm, uint32_t max_samples,
                           uint32_t *got);
    void (*mic_close)(void *ctx, void *stream);
    /* USB output follows the same foreground/owner mode checks as Lua (#21). */
    giii_err_t (*usb_lease)(void *ctx, giii_owner_t o, uint8_t kind, bool on);
    giii_err_t (*usb_send)(void *ctx, giii_owner_t o, uint8_t what, const uint8_t *data,
                           size_t len);
    const char *(*usb_mode)(void *ctx);
    /* Bus Broker / device registry (#26), opaque to avoid including service headers here. */
    void *(*bus)(void *ctx);
    void *(*devices)(void *ctx);
    /* The app is gone (after every handle was closed): drop its screen layer etc. */
    void (*app_exit)(void *ctx, giii_owner_t o);
    void *ctx;
    giii_net_app_t *network; /* shared network/BLE broker facade, optional */
} giii_wasm_host_t;

typedef struct {
    uint64_t exec_us; /* time in app code + host calls, all events (runtime-side timing) */
    uint32_t events;
    uint32_t max_event_us;
    uint64_t host_us; /* time spent inside host calls */
    uint32_t host_calls;
    uint32_t mem_bytes, mem_peak; /* charged to the app */
    uint32_t traps;
    char last_trap[128];
    char stack[384]; /* call stack of the last trap (function names when present) */
} giii_wasm_stats_t;

typedef struct giii_wasm_runtime {
    giii_runtime_t runtime;
    giii_supervisor_t *sup;
    const giii_wasm_host_t *host;
    uint32_t fuel_per_event; /* instructions per event (default 4M) */
    uint32_t max_module;     /* bytes (default 2 MB) */
    uint32_t stack_size;     /* WASM operand / frame stack (default 16 KB) */
    int64_t (*now_us)(void *ctx);
    void *now_ctx;
    giii_wasm_stats_t last_exit; /* stats of the most recent app that ended */
} giii_wasm_runtime_t;

giii_err_t giii_wasm_runtime_init(giii_wasm_runtime_t *rt, giii_supervisor_t *sup,
                                  const giii_wasm_host_t *host);
/* Live statistics of a running app (developer CLI, #20 logs). */
giii_err_t giii_wasm_stats(giii_wasm_runtime_t *rt, giii_owner_t app, giii_wasm_stats_t *out);
/* The checks done before start, usable on their own (tools, the package manager). */
giii_err_t giii_wasm_check_module(giii_wasm_runtime_t *rt, const uint8_t *wasm, size_t len,
                                  char *why, size_t why_len);

#ifdef __cplusplus
}
#endif
