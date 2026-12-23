/*
 * GiiiCon WASM app SDK, C/C++ (#9). Header only; build with
 *
 *   clang --target=wasm32 -O2 -nostdlib -Wl,--no-entry -Wl,--export=giii_event \
 *         -Wl,--export=giii_start -Wl,--export=memory -I sdk/wasm/include app.c -o app.wasm
 *
 * ABI v1: the imports below are everything an app can reach (no WASI, no files or
 * sockets of its own). Errors are negative giii_err_t values; handles are opaque.
 * The same .wasm runs in the host test environment and on the device.
 */
#ifndef GIII_WASM_H
#define GIII_WASM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_IMPORT(name) __attribute__((import_module("giii"), import_name(#name)))

GIII_IMPORT(abi_version) int32_t giii_abi_version(void);
GIII_IMPORT(log) void giii_log_raw(int32_t level, const char *msg, uint32_t len);
GIII_IMPORT(time_us) int64_t giii_time_us(void);
/* 0 supported, 1 present but unavailable, 2 unsupported: pick the fallback yourself. */
GIII_IMPORT(feature) int32_t giii_feature_raw(const char *name, uint32_t len);
GIII_IMPORT(exit) void giii_exit(int32_t code);

GIII_IMPORT(gfx_size) int32_t giii_gfx_size(int32_t which); /* 0 width, 1 height */
/* One batch of drawing commands (components/giii_gfx/include/giii/gfx/cmd.h) per frame. */
GIII_IMPORT(gfx_submit)
int32_t giii_gfx_submit(const uint8_t *cmds, uint32_t len, const int32_t *sprites, uint32_t n);
GIII_IMPORT(sprite_create)
int32_t giii_sprite_create(int32_t w, int32_t h, const uint16_t *rgb565, uint32_t bytes);
GIII_IMPORT(sprite_destroy) int32_t giii_sprite_destroy(int32_t sprite);

GIII_IMPORT(pcm_open) int32_t giii_pcm_open(int32_t rate, int32_t channels);
GIII_IMPORT(pcm_write) int32_t giii_pcm_write(int32_t pcm, const int16_t *frames, int32_t count);
GIII_IMPORT(pcm_close) int32_t giii_pcm_close(int32_t pcm);

GIII_IMPORT(cam_open) int32_t giii_cam_open(int32_t w, int32_t h, int32_t fmt, int32_t fps);
typedef struct {
    uint32_t x, y, w, h, fmt;
    uint32_t dst; /* pointer into this module's memory */
    uint32_t cap;
} giii_cam_copy_t;
GIII_IMPORT(cam_copy) int32_t giii_cam_copy(int32_t cam, int32_t frame, const giii_cam_copy_t *req);
GIII_IMPORT(cam_release) int32_t giii_cam_release(int32_t cam, int32_t frame);
GIII_IMPORT(cam_close) int32_t giii_cam_close(int32_t cam);

/* Additive service imports. Samples are int16 LE; limits: 4096 samples / call, saves 64 KB. */
GIII_IMPORT(mic_open) int32_t giii_mic_open(int32_t rate, int32_t mode);
GIII_IMPORT(mic_read) int32_t giii_mic_read(int32_t mic, int16_t *pcm, int32_t samples);
GIII_IMPORT(mic_close) int32_t giii_mic_close(int32_t mic);
enum { GIII_MIC1 = 1, GIII_MIC2 = 2, GIII_MIC_BOTH = 3, GIII_MIC_MONO = 4 };
typedef struct {
    uint8_t sensor, quality, flags, reserved;
    uint32_t missed;
    int64_t t_us;
    float v[4];
} giii_sensor_sample_t;
GIII_IMPORT(sensor_open) int32_t giii_sensor_open(int32_t kind, int32_t hz);
GIII_IMPORT(sensor_read) int32_t giii_sensor_read(int32_t sensor, giii_sensor_sample_t *sample);
GIII_IMPORT(sensor_close) int32_t giii_sensor_close(int32_t sensor);
/* Slot: 1..24 lower-case letters/digits/_/-, no paths. read returns bytes; write/remove return 0.
 */
GIII_IMPORT(save_write)
int32_t giii_save_write(const char *slot, uint32_t n, const void *data, uint32_t len);
GIII_IMPORT(save_read)
int32_t giii_save_read(const char *slot, uint32_t n, void *data, uint32_t cap);
GIII_IMPORT(save_remove) int32_t giii_save_remove(const char *slot, uint32_t n);

/* External hardware, fixed layouts with no native pointers; clock/timeout 0 use defaults. */
typedef struct {
    char port[4];                      /* connector id, e.g. "A"; internal buses are not exposed */
    uint8_t fn, naddr, pins, reserved; /* fn: 1 I2C, 2 GPIO, 3 UART */
    uint8_t addrs[8];
    uint32_t hz, timeout_ms, baud;
    uint16_t power_ma;
    uint8_t modes[2];
} giii_bus_request_t;
GIII_IMPORT(bus_open) int32_t giii_bus_open(const giii_bus_request_t *request);
GIII_IMPORT(bus_i2c)
int32_t giii_bus_i2c(int32_t lease, int32_t address, const void *write, uint32_t wn, void *read,
                     uint32_t rn); /* 0..64 bytes each; returns read byte count */
GIII_IMPORT(bus_close) int32_t giii_bus_close(int32_t lease);
/* Enumerate indices 0..23; NOT_FOUND means unused index. Reserved bytes are zero. */
typedef struct {
    uint8_t source, nvalue, reserved[6];
    int64_t t_us;
    float value[3];
    char name[24], feature[32], unit[8];
    uint8_t tail[4];
} giii_device_t;
GIII_IMPORT(device_read) int32_t giii_device_read(int32_t index, giii_device_t *device);
/* kind=1 HID or 2 MIDI; send what=1 pad[7], 2 keys[8], 3 MIDI USB event packets[4..64]. */
GIII_IMPORT(usb_open) int32_t giii_usb_open(int32_t kind);
GIII_IMPORT(usb_close) int32_t giii_usb_close(void);
GIII_IMPORT(usb_send) int32_t giii_usb_send(int32_t what, const void *data, uint32_t len);
GIII_IMPORT(usb_mode)
int32_t giii_usb_mode(char *mode, uint32_t cap); /* includes NUL; returns len */

/* Events (giii_event's `type`), same numbers as the OS (sdk/include/giii/...). */
enum {
    GIII_EV_START = 1,
    GIII_EV_FOREGROUND = 2,
    GIII_EV_BACKGROUND = 3,
    GIII_EV_SUSPEND = 4,
    GIII_EV_RESUME = 5,
    GIII_EV_STOP = 6,
    GIII_EV_TICK = 64,
    GIII_EV_INPUT = 65,
    GIII_EV_SENSOR = 66,
};

/* The app implements these (export them). */
int32_t giii_event(int32_t type, int32_t a, int32_t b, int32_t handle, int64_t t_us);
int32_t giii_start(void);

/* --- helpers --------------------------------------------------------------------------- */

static inline uint32_t giii__strlen(const char *s)
{
    uint32_t n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

static inline void giii_log(int32_t level, const char *msg)
{
    giii_log_raw(level, msg, giii__strlen(msg));
}

static inline int32_t giii_feature(const char *name)
{
    return giii_feature_raw(name, giii__strlen(name));
}

static inline uint16_t giii_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

/* A command batch built in the app's memory. */
typedef struct {
    uint8_t *buf;
    uint32_t len, cap;
} giii_batch_t;

static inline void giii__put(giii_batch_t *b, const void *p, uint32_t n)
{
    if (b->len + n > b->cap) {
        b->cap = 0; /* overflow: the batch is dropped as a whole */
        return;
    }
    const uint8_t *s = (const uint8_t *)p;
    for (uint32_t i = 0; i < n; i++) {
        b->buf[b->len + i] = s[i];
    }
    b->len += n;
}

static inline void giii__u8(giii_batch_t *b, uint8_t v)
{
    giii__put(b, &v, 1);
}

static inline void giii__i16(giii_batch_t *b, int16_t v)
{
    uint8_t p[2] = {(uint8_t)v, (uint8_t)((uint16_t)v >> 8)};
    giii__put(b, p, 2);
}

static inline void giii_clear(giii_batch_t *b, uint16_t c)
{
    giii__u8(b, 0x01);
    giii__i16(b, (int16_t)c);
}

static inline void giii_fill_rect(giii_batch_t *b, int16_t x, int16_t y, int16_t w, int16_t h,
                                  uint16_t c)
{
    giii__u8(b, 0x02);
    giii__i16(b, x);
    giii__i16(b, y);
    giii__i16(b, w);
    giii__i16(b, h);
    giii__i16(b, (int16_t)c);
}

static inline void giii_text(giii_batch_t *b, int16_t x, int16_t y, int16_t w, int16_t h,
                             uint16_t c, const char *s)
{
    uint32_t n = giii__strlen(s);
    giii__u8(b, 0x05);
    giii__i16(b, x);
    giii__i16(b, y);
    giii__i16(b, w);
    giii__i16(b, h);
    giii__i16(b, (int16_t)c);
    giii__u8(b, 1);
    giii__i16(b, (int16_t)n);
    giii__put(b, s, n);
}

static inline void giii_blit(giii_batch_t *b, uint8_t sprite, int16_t dx, int16_t dy, int16_t sx,
                             int16_t sy, int16_t sw, int16_t sh)
{
    giii__u8(b, 0x06);
    giii__u8(b, sprite);
    giii__i16(b, dx);
    giii__i16(b, dy);
    giii__i16(b, sx);
    giii__i16(b, sy);
    giii__i16(b, sw);
    giii__i16(b, sh);
    int32_t key = -1;
    giii__put(b, &key, 4);
}

static inline int32_t giii_submit(const giii_batch_t *b, const int32_t *sprites, uint32_t n)
{
    return b->cap == 0 ? -17 /* GIII_ERR_OVERFLOW */ : giii_gfx_submit(b->buf, b->len, sprites, n);
}

#ifdef __cplusplus
}
#endif

#endif
