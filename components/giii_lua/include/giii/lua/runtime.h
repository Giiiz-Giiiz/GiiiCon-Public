/*
 * Lua app runtime ("lua", #10) on Lua 5.4.7.
 *
 * - One lua_State per app with its own allocator: every byte Lua allocates is
 *   charged to the app's supervisor budget, so a runaway table fails inside the
 *   app ("not enough memory") instead of starving the OS.
 * - Apps ship Lua *source*. Binary chunks are refused everywhere (load, require,
 *   the entry): untrusted bytecode can break the VM. Source is compiled on the
 *   device; see ADR-011 for the cache policy.
 * - What an app gets: the base library without dofile / loadfile, a `load` that
 *   only takes text, coroutine, math, string (without dump), table, utf8, a
 *   `require` that resolves only modules inside its own bundle (and the bundled
 *   copies of its declared dependencies), and the `giii` table below. No io, os,
 *   debug or package: nothing names a host path.
 * - Each event runs with a VM instruction budget (count hook). Past it the app
 *   is stopped even when it hides inside pcall / coroutines: the hook then fires
 *   on every instruction and re-raises until the app has unwound. C code that
 *   the hook cannot see is bounded separately: pattern matching counts its steps
 *   (components/lua/lstrlib_budget.c), big strings / tables hit the memory budget,
 *   and every giii.* call bounds its input.
 * - Real-time audio stays in the audio service: Lua writes PCM or tones into a
 *   ring the mixer reads, so a GC pause delays the app, not the sound.
 * - Hot reload (USB developer session, #20): giii_lua_reload() closes every
 *   handle (audio, camera, sensors, microphone, sprites), drops timers and
 *   handlers with the old state and starts the new bundle in place.
 *
 * Bundle (the app's image): "GLB1", u16 count, then per file
 *   u8 name length, name, u32 length, bytes. Names are relative paths ending in
 *   ".lua" ([a-z0-9_./-]); a dependency's files are named "dep:<package id>/<path>".
 *   require("a.b") loads "a/b.lua"; require("<package id>:a.b") loads that
 *   dependency's "a/b.lua".
 *
 * Not verified on hardware; frame-time comparisons with WASM / native are hw.lua.*.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/supervisor.h"
#include "giii/sensor/sensor.h"
#include "giii/storage/fs.h"
#include "giii/wasm/runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_LUA_ABI 1
#define GIII_LUA_MAX_TIMERS 32
#define GIII_LUA_MAX_FILES 64

/*
 * What the bindings reach. `app` is the same host the WASM runtime uses (#9):
 * graphics, PCM out, camera, log, feature discovery and the exit hook, so both
 * runtimes return the same values, units and errors. NULL members: absent.
 */
typedef struct {
    const giii_wasm_host_t *app;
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
    /* giii.share(action, type, data) (#25): hand data to another app; the OS asks the owner
     * which one (share targets, viewers). Optional. */
    giii_err_t (*share)(void *ctx, giii_owner_t o, const char *action, const char *type,
                        const char *data, size_t len);
    /* giii.usb (#21): an output lease (kind 1 HID, 2 MIDI; on = open), and what goes out:
     * what 1 gamepad (buttons lo, hi, hat, x, y, z, rz), 2 keyboard (modifiers, 6 keys),
     * 3 MIDI (1..3 bytes). mode: "charge", "sync", "controller", "midi", "host". Optional. */
    giii_err_t (*usb_lease)(void *ctx, giii_owner_t o, uint8_t kind, bool on);
    giii_err_t (*usb_send)(void *ctx, giii_owner_t o, uint8_t what, const uint8_t *data,
                           size_t len);
    const char *(*usb_mode)(void *ctx);
    /* giii.bus / giii.devices (#26): the Bus Broker and the device registry the app uses
     * (giii_bus_t / giii_devreg_t from giii/bus.h). NULL: not on this device. */
    void *(*bus)(void *ctx);
    void *(*devices)(void *ctx);
    void *ctx;
} giii_lua_host_t;

typedef struct {
    uint64_t exec_us; /* time in Lua code + host calls (includes GC work) */
    uint32_t events;
    uint32_t max_event_us;
    uint64_t host_us;
    uint32_t host_calls;
    uint32_t mem_bytes, mem_peak; /* charged to the app */
    uint32_t errors;
    uint32_t reloads;
    char last_error[160];
    char traceback[384];
} giii_lua_stats_t;

typedef struct giii_lua_runtime {
    giii_runtime_t runtime;
    giii_supervisor_t *sup;
    const giii_lua_host_t *host;
    bool deterministic; /* simulator: seed Lua PRNG before the unchanged bundle runs */
    uint32_t deterministic_seed;
    uint32_t steps_per_event; /* VM instructions per event (default 4M) */
    uint32_t max_bundle;      /* bytes (default 1 MB) */
    int64_t (*now_us)(void *ctx);
    void *now_ctx;
    giii_lua_stats_t last_exit; /* stats of the most recent app that ended */
} giii_lua_runtime_t;

giii_err_t giii_lua_runtime_init(giii_lua_runtime_t *rt, giii_supervisor_t *sup,
                                 const giii_lua_host_t *host);
giii_err_t giii_lua_stats(giii_lua_runtime_t *rt, giii_owner_t app, giii_lua_stats_t *out);
/* Bundle layout, names, the entry, and that every file compiles as text. */
giii_err_t giii_lua_check_bundle(giii_lua_runtime_t *rt, const uint8_t *img, size_t len,
                                 const char *entry, char *why, size_t why_len);
/*
 * Replaces a running app's code. A bundle that does not check leaves the old code
 * running (GIII_ERR_CORRUPT / _INVALID_ARG with `why`); an error in the new main
 * chunk is reported the same way and the caller decides whether to stop the app.
 */
giii_err_t giii_lua_reload(giii_lua_runtime_t *rt, giii_owner_t app, const uint8_t *img, size_t len,
                           char *why, size_t why_len);

/*
 * Bundles the .lua files under each of `dirs` (a package's directory, then its
 * dependencies'), naming them prefixes[i] + relative path. Other files stay on disk.
 * `*out` is malloc'd; the caller frees it.
 */
giii_err_t giii_lua_bundle_dirs(const giii_fs_t *fs, const char *const *dirs,
                                const char *const *prefixes, int n, uint8_t **out, size_t *len,
                                char *why, size_t why_len);

/* Bundle writer: appends one file at `*off`; false when `cap` is too small or the name bad. */
bool giii_lua_bundle_begin(uint8_t *out, size_t cap, size_t *off);
bool giii_lua_bundle_add(uint8_t *out, size_t cap, size_t *off, const char *name, const void *data,
                         size_t len);

#ifdef __cplusplus
}
#endif
