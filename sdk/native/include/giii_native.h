/*
 * GiiiCon native app SDK (#11): machine code for the ESP32-S3, loaded from a package
 * (runtime "native-elf") without rebuilding the OS.
 *
 * Native code runs OUTSIDE the sandbox. It can corrupt the OS's memory, and permission
 * checks cannot contain it. It runs only after the owner gave Native Trust for it
 * (a separate consent when it is installed). An auto-started native app that crashes is
 * disabled for the next boot.
 *
 * Build (sdk/native/template): xtensa-esp32s3-elf-gcc with
 *   -fPIC -shared -nostdlib -nostartfiles -e giii_native_main -mlongcalls
 *   -ffunction-sections -fdata-sections -Wl,--gc-sections -fvisibility=hidden ... -lgcc
 * Everything the app calls must be in the symbol list of its ABI version
 * (sdk/native/symbols.txt). The OS refuses an ELF that imports anything else, uses a
 * relocation it does not know, has sections larger than allowed or a different ABI
 * major, before any of its code runs.
 *
 * Two levels:
 *   - service C ABI (this header, GIII_NATIVE_ABI 1.x): kept compatible within a major
 *     version; minors only add symbols.
 *   - expert API (GIII_NATIVE_EXPERT, needs the "experimental" permission): tasks, DMA
 *     memory and providers. Tied to the OS version; may change with any OS release.
 *
 * Errors are negative giii_err_t values (the same numbers WASM and Lua use).
 */
#ifndef GIII_NATIVE_H
#define GIII_NATIVE_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_NATIVE_ABI_MAJOR 1
#define GIII_NATIVE_ABI_MINOR 0

/* --- the app's identity card ------------------------------------------------------------ */

/* Read by the OS from the ELF file before loading (section .giii.abi). */
typedef struct {
    char magic[4];       /* "GNA1" */
    uint16_t major;      /* GIII_NATIVE_ABI_MAJOR the app was built for */
    uint16_t minor;      /* GIII_NATIVE_ABI_MINOR: the device must have at least this */
    uint8_t symbols[16]; /* first 16 bytes of SHA-256 of that minor's symbol list */
    uint8_t expert;      /* 1: uses the expert API (OS-version bound) */
    uint8_t reserved[7];
} giii_native_abi_t;

/* GIII_NATIVE_SYMBOLS_1_0 is generated into sdk/native/include/giii_native_symbols.h */
#include "giii_native_symbols.h"

#define GIII_NATIVE_ABI_NOTE(expert_api)                                                           \
    __attribute__((section(".giii.abi"), used, visibility("default")))                             \
    const giii_native_abi_t giii_native_abi = {{'G', 'N', 'A', '1'},  GIII_NATIVE_ABI_MAJOR,       \
                                               GIII_NATIVE_ABI_MINOR, GIII_NATIVE_SYMBOLS_1_0,     \
                                               (expert_api),          {0}}

/* --- events --------------------------------------------------------------------------- */

typedef struct {
    uint32_t type; /* same numbers as WASM / Lua: 1 START, 2 FOREGROUND, ... 64 TICK, 65 INPUT */
    int32_t a, b;
    uint32_t handle;
    int64_t t_us;
} giii_native_event_t;

enum {
    GIII_NEV_START = 1,
    GIII_NEV_FOREGROUND = 2,
    GIII_NEV_BACKGROUND = 3,
    GIII_NEV_SUSPEND = 4,
    GIII_NEV_RESUME = 5,
    GIII_NEV_STOP = 6,
    GIII_NEV_TICK = 64,
    GIII_NEV_INPUT = 65, /* a = kind | phase << 8 | code << 16; b = value or x | y << 16 */
    GIII_NEV_SENSOR = 66,
};

typedef struct {
    /* Return 0 to keep running; anything else stops the app as failed. Must return:
     * the OS cannot interrupt native code (a handler that never returns needs a reboot). */
    int32_t (*on_event)(const giii_native_event_t *ev);
} giii_native_app_t;

/* The entry point (-e giii_native_main): called once after loading. */
typedef const giii_native_app_t *(*giii_native_main_fn)(void);

typedef struct {
    float v[4];
    int32_t quality; /* 0 good .. 3 unavailable */
    uint32_t missed;
    int64_t t_us;
} giii_native_sample_t;

/* The OS includes this header for the types only (its own giii_log differs). */
#ifndef GIII_NATIVE_TYPES_ONLY
const giii_native_app_t *giii_native_main(void);

/* --- service C ABI 1.0 --------------------------------------------------------------- */

int32_t giii_abi_version(void); /* GIII_NATIVE_ABI_MAJOR << 16 | minor of the device */
void giii_log(int32_t level, const char *msg, uint32_t len);
int64_t giii_time_us(void);
int32_t giii_feature(const char *name); /* 0 supported, 1 unavailable, 2 unsupported */
/* Asks the OS to end the app once the current handler returns. */
void giii_exit(int32_t code);

/* Graphics: a command batch (as WASM, components/giii_gfx/include/giii/gfx/cmd.h), or
 * direct access to the app's 320x240 RGB565 surface followed by a present. */
int32_t giii_gfx_size(int32_t which); /* 0 width, 1 height */
int32_t giii_gfx_submit(const uint8_t *cmds, uint32_t len, const int32_t *sprites, uint32_t n);
int32_t giii_gfx_surface(uint16_t **pixels, int32_t *stride);
int32_t giii_gfx_present(int32_t x, int32_t y, int32_t w, int32_t h);
int32_t giii_sprite_create(int32_t w, int32_t h, const uint16_t *rgb565, uint32_t bytes);
int32_t giii_sprite_destroy(int32_t sprite);

/* Sound: PCM into the mixer's ring (the audio service mixes in real time). */
int32_t giii_pcm_open(int32_t rate, int32_t channels);
int32_t giii_pcm_write(int32_t pcm, const int16_t *frames, int32_t count);
int32_t giii_pcm_close(int32_t pcm);
int32_t giii_mic_open(int32_t rate, int32_t mode); /* mode 1 mic1, 2 mic2, 3 both, 4 mono */
int32_t giii_mic_read(int32_t mic, int16_t *samples, int32_t max);
int32_t giii_mic_close(int32_t mic);

/* Camera: frames come as events; copy (and convert) the part you need, then release. */
int32_t giii_cam_open(int32_t w, int32_t h, int32_t fmt, int32_t fps);
int32_t giii_cam_copy(int32_t cam, int32_t frame, int32_t x, int32_t y, int32_t w, int32_t h,
                      int32_t fmt, uint8_t *dst, uint32_t cap);
int32_t giii_cam_release(int32_t cam, int32_t frame);
int32_t giii_cam_close(int32_t cam);

/* Sensors: "accel", "gyro", "mag", "light", "proximity", "orientation". */
int32_t giii_sensor_open(const char *kind, int32_t hz);
int32_t giii_sensor_read(int32_t sensor, giii_native_sample_t *out);
int32_t giii_sensor_close(int32_t sensor);

/* The app's own save slots (up to 64 KB each). */
int32_t giii_save_write(const char *slot, const void *data, uint32_t len);
int32_t giii_save_read(const char *slot, void *buf, uint32_t cap); /* bytes read */
int32_t giii_save_remove(const char *slot);

/* Memory: malloc / calloc / realloc / free are charged to the app's budget and all
 * freed when it ends. Also exported: memcpy memmove memset memcmp strlen strcmp strncmp
 * strchr strrchr strcpy strncpy snprintf vsnprintf, and sinf cosf tanf atan2f sqrtf powf
 * expf logf floorf ceilf fabsf fmodf sin cos sqrt pow floor ceil fabs fmod. */

/* --- expert API (OS-version bound; needs the "experimental" permission) --------------- */

#ifdef GIII_NATIVE_EXPERT
/* A task of the app. It must return soon after giii_task_should_stop() becomes true; a
 * task that does not stop when the app ends makes the OS restart and disable the app. */
typedef void (*giii_task_fn)(void *arg);
int32_t giii_task_create(giii_task_fn fn, void *arg, uint32_t stack_bytes, int32_t priority);
int32_t giii_task_should_stop(void);
/* DMA-capable internal memory (charged like malloc, freed when the app ends). */
void *giii_dma_alloc(uint32_t bytes);
void giii_dma_free(void *p);
/* Providers: an extension offers `ops` under a name; apps use it. While anyone uses it,
 * the provider is not unloaded (the users are stopped first). */
int32_t giii_provide(const char *name, uint32_t version, const void *ops);
const void *giii_use(const char *name, uint32_t min_version);
#endif /* GIII_NATIVE_EXPERT */
#endif /* GIII_NATIVE_TYPES_ONLY */

#ifdef __cplusplus
}
#endif

#endif
