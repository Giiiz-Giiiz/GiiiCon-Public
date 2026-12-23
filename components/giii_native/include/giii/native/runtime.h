/*
 * Native app runtime ("native-elf", #11).
 *
 * What it does and does not promise:
 *   - Before loading: giii_native_inspect (giii/native/elf.h) on the file, then the
 *     Native Trust check (GIII_PERM_NATIVE granted at install, separately from the
 *     ordinary consent) and, for the expert API, the "experimental" permission.
 *   - Code and data sizes, every malloc / calloc / realloc and DMA buffer are charged to
 *     the app's supervisor budget; everything is freed when the app ends, as are its
 *     handles (audio, camera, sensors, microphone, sprites) and their leases.
 *   - Lifetimes: app tasks, DMA buffers and providers are registered here. The code is
 *     unloaded only when none of them is left: users of a provider are stopped first,
 *     and a task that does not stop when asked makes the OS restart (host->reboot_recovery;
 *     the crash guard then disables the app) instead of unloading code that still runs.
 *   - Crash guard: the host is told while native code of an app is running
 *     (host->running). A crash leaves that mark set; the firmware disables the app on the
 *     next boot (host->disabled) until it is reinstalled or re-enabled.
 *   - NOT promised: isolation. Native code shares the address space and the CPU with the
 *     OS; it can corrupt anything and cannot be interrupted (runtime.interruptible is
 *     false). That is why it needs Native Trust.
 *
 * The loader is a backend (`giii_native_loader_t`): Espressif elf_loader on the device,
 * an in-process stand-in in the host tests.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/supervisor.h"
#include "giii/lua/runtime.h" /* giii_lua_host_t: the app services shared by every runtime */
#include "giii/native/elf.h"

#ifndef GIII_NATIVE_TYPES_ONLY
#define GIII_NATIVE_TYPES_ONLY /* the OS has its own giii_log: types only */
#endif
#include "giii_native.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_NATIVE_MAX_TASKS 4
#define GIII_NATIVE_MAX_PROVIDERS 8

typedef struct {
    /* Copies the code into executable memory, relocates it and returns the entry point.
     * Called only for an ELF that passed giii_native_inspect. */
    giii_err_t (*load)(void *ctx, const uint8_t *elf, size_t len, void **module,
                       giii_native_main_fn *entry, char *why, size_t why_len);
    void (*unload)(void *ctx, void *module);
    /* Expert tasks (NULL: not available). `start` runs fn(arg) on a new task that knows
     * its app (giii_native_task_app). `join` waits up to `ms` for it to return. */
    giii_err_t (*task_start)(void *ctx, void (*fn)(void *), void *arg, uint32_t stack, int32_t prio,
                             void *app, void **task);
    bool (*task_join)(void *ctx, void *task, uint32_t ms);
    void *(*task_app)(void *ctx); /* the app of the calling task, NULL for the OS task */
    void *(*dma_alloc)(void *ctx, size_t bytes);
    void (*dma_free)(void *ctx, void *p);
    /* App tasks call malloc too: the runtime's own lists are guarded by this (optional). */
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    void *ctx;
} giii_native_loader_t;

typedef struct {
    const giii_lua_host_t *services; /* gfx, audio, camera, sensors, mic, saves, log */
    /* Crash guard: `on` while native code of `id` runs (persist across a reset). */
    void (*running)(void *ctx, const char *id, bool on);
    /* An app the OS disabled after it crashed (launch refused with the reason). */
    bool (*disabled)(void *ctx, const char *id);
    /* The code cannot be unloaded safely (a task did not stop): restart the device. */
    void (*reboot_recovery)(void *ctx, const char *why);
    void *ctx;
} giii_native_host_t;

typedef struct {
    uint64_t exec_us;
    uint32_t events;
    uint32_t max_event_us;
    uint32_t mem_bytes, mem_peak; /* charged: code + data + heap */
    uint32_t heap_blocks;         /* malloc'd blocks still held */
    uint32_t tasks, providers_used;
    char last_error[160];
} giii_native_stats_t;

typedef struct giii_native_runtime {
    giii_runtime_t runtime;
    giii_supervisor_t *sup;
    const giii_native_host_t *host;
    const giii_native_loader_t *loader;
    giii_native_limits_t limits;
    int64_t (*now_us)(void *ctx);
    void *now_ctx;
    uint32_t task_stop_ms; /* how long a task gets to return when its app ends (500) */
    giii_native_stats_t last_exit;
    /* providers registered by extensions (giii_provide) */
    struct {
        bool used;
        char name[32];
        uint32_t version;
        const void *ops;
        void *owner; /* app_t */
        uint16_t refs;
    } providers[GIII_NATIVE_MAX_PROVIDERS];
    void *stuck[GIII_NATIVE_MAX_PROVIDERS]; /* apps whose tasks did not stop (app_t) */
} giii_native_runtime_t;

giii_err_t giii_native_runtime_init(giii_native_runtime_t *rt, giii_supervisor_t *sup,
                                    const giii_native_host_t *host,
                                    const giii_native_loader_t *loader);
/* Retries apps whose tasks did not stop in time (only reached when reboot_recovery
 * returns, as in tests): their code is unloaded once the tasks are gone. */
void giii_native_poll(giii_native_runtime_t *rt);
giii_err_t giii_native_stats(giii_native_runtime_t *rt, giii_owner_t app, giii_native_stats_t *out);

/* For the loader backend's task trampoline: run `fn(arg)` as a task of `app`. */
void giii_native_task_body(void *app, void (*fn)(void *), void *arg);

/* The symbol table (the device side of sdk/native/symbols.txt). */
typedef struct {
    const char *name;
    void *addr;
    uint8_t since_minor; /* first ABI 1.x that has it */
    bool expert;
} giii_native_export_t;
const giii_native_export_t *giii_native_exports(size_t *count);

#ifdef __cplusplus
}
#endif
