/*
 * Camera service ("giii.camera", #15): GC0308 frames for apps.
 *
 * - Modes are listed from what the sensor and the OS actually offer
 *   (RGB565 / GRAY8 / YUV422; the GC0308 has no JPEG output, compression is an
 *   explicit software step). A combination that is not offered is refused up
 *   front with the reason (memory for the buffers, a load profile such as
 *   Wi-Fi traffic or recording).
 * - One app at a time holds the camera; it needs GIII_PERM_CAMERA, must be in
 *   the foreground, and shows the OS camera indicator. Background, revoke,
 *   exit or crash stop the capture and take every frame back.
 * - Frames are lent, not copied: the app gets a frame id, may read it in place
 *   (native / renderer) or copy a validated rectangle (VM), and must give it
 *   back before its deadline. A slow app does not hold buffers forever:
 *   expired frames are reclaimed and new frames are dropped (and counted)
 *   while the app holds its share.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/supervisor.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_PIX_RGB565 = 1, /* little-endian 5-6-5, as the canvas (#12) uses */
    GIII_PIX_GRAY8 = 2,
    GIII_PIX_YUV422 = 3, /* YUYV */
    GIII_PIX_JPEG = 4,   /* listed only to refuse it with the reason */
} giii_pixfmt_t;

typedef struct {
    uint16_t w, h;
    uint8_t fmt;
    uint8_t fps;
} giii_cam_mode_t;

uint8_t giii_pix_bytes(uint8_t fmt); /* bytes per pixel, 0 for compressed */

/* --- frames ------------------------------------------------------------------------ */

typedef struct {
    const uint8_t *data;
    size_t len;
    uint16_t w, h;
    uint16_t stride; /* bytes per row */
    uint8_t fmt;
    int64_t t_us;
    uint32_t seq;
    void *be_ref; /* the backend's buffer, given back with release() */
} giii_frame_t;

typedef struct {
    uint16_t x, y, w, h;
} giii_img_rect_t;

/* --- backend (sensor driver) ------------------------------------------------------- */

typedef struct {
    giii_err_t (*start)(void *ctx, const giii_cam_mode_t *mode, uint8_t buffers);
    void (*stop)(void *ctx);
    void (*release)(void *ctx, void *be_ref);
    void *ctx;
} giii_cam_backend_t;

/* --- load profiles: which modes are offered next to what ---------------------------- */

#define GIII_LOAD_WIFI 0x01      /* Wi-Fi transfer in progress */
#define GIII_LOAD_RECORDING 0x02 /* audio capture running */
#define GIII_LOAD_SD 0x04        /* SD streaming */

typedef struct {
    uint16_t max_w, max_h;
    uint8_t max_fps;
    uint8_t loads; /* GIII_LOAD_* this row applies to (all set bits must be active) */
    bool measured; /* false until hardware results replace the design value (#15) */
} giii_cam_offer_t;

#define GIII_CAM_MAX_OFFERS 8

/* --- events -------------------------------------------------------------------------- */

typedef enum {
    GIII_CAM_EV_FRAME = 1,   /* frame id ready to read */
    GIII_CAM_EV_DROPPED = 2, /* value = frames dropped since the last event (backpressure) */
    GIII_CAM_EV_EXPIRED = 3, /* a frame was taken back: the app held it too long */
    GIII_CAM_EV_STOPPED = 4, /* err: why (background, revoke, sensor error) */
} giii_cam_event_t;

#define GIII_CAM_MAX_HELD 4

typedef struct {
    bool used;
    uint16_t id;
    int64_t deadline_us;
    giii_frame_t f;
} giii_cam_held_t;

typedef struct {
    giii_cam_backend_t be;
    giii_supervisor_t *sup;
    void (*deliver)(void *ctx, giii_owner_t owner, uint8_t ev, uint16_t frame, int32_t value,
                    giii_err_t err);
    void (*indicator)(void *ctx, bool in_use);
    void *ctx;
    uint32_t (*free_psram)(void *ctx); /* bytes the frame buffers may take */
    giii_cam_offer_t offers[GIII_CAM_MAX_OFFERS];
    uint8_t noffers;
    uint8_t load;
    /* session */
    bool open;
    giii_owner_t owner;
    giii_cam_mode_t mode;
    uint8_t buffers;
    uint32_t hold_us;
    giii_cam_held_t held[GIII_CAM_MAX_HELD];
    uint16_t next_id;
    giii_owner_t foreground;
    /* stats */
    uint32_t frames, dropped, expired, invalid, pending_drop;
} giii_camera_t;

typedef struct {
    giii_cam_backend_t backend;
    giii_supervisor_t *sup;
    void (*deliver)(void *ctx, giii_owner_t owner, uint8_t ev, uint16_t frame, int32_t value,
                    giii_err_t err);
    void (*indicator)(void *ctx, bool in_use);
    uint32_t (*free_psram)(void *ctx);
    void *ctx;
} giii_camera_config_t;

giii_err_t giii_camera_init(giii_camera_t *c, const giii_camera_config_t *cfg);
giii_err_t giii_camera_attach(giii_camera_t *c);

/* What the GC0308 path can deliver at all (independent of load). */
size_t giii_camera_modes(const giii_camera_t *c, giii_cam_mode_t *out, size_t max);
/* Would this be offered now? GIII_OK, or an error and the reason. */
giii_err_t giii_camera_check(const giii_camera_t *c, const giii_cam_mode_t *m, uint8_t buffers,
                             char *why, size_t why_len);
void giii_camera_set_load(giii_camera_t *c, uint8_t load);
void giii_camera_set_foreground(giii_camera_t *c, giii_owner_t owner);

giii_err_t giii_camera_open(giii_camera_t *c, giii_owner_t owner, const giii_cam_mode_t *m,
                            uint8_t buffers, char *why, size_t why_len);
giii_err_t giii_camera_close(giii_camera_t *c, giii_owner_t owner);
bool giii_camera_in_use(const giii_camera_t *c);

/* The frame the app was told about; read in place (it stays valid until release / deadline). */
const giii_frame_t *giii_camera_frame(const giii_camera_t *c, giii_owner_t owner, uint16_t id);
/* Copies a rectangle into app memory, converting to fmt (RGB565 -> GRAY8 or same). */
giii_err_t giii_camera_copy(giii_camera_t *c, giii_owner_t owner, uint16_t id,
                            const giii_img_rect_t *r, uint8_t fmt, uint8_t *dst, size_t cap,
                            size_t *out_len);
giii_err_t giii_camera_release(giii_camera_t *c, giii_owner_t owner, uint16_t id);

/* Backend side. */
void giii_camera_frame_in(giii_camera_t *c, const giii_frame_t *f, int64_t now_us);
void giii_camera_error(giii_camera_t *c, giii_err_t err);
void giii_camera_tick(giii_camera_t *c, int64_t now_us);
void giii_camera_owner_exit(giii_camera_t *c, giii_owner_t owner);

/* --- image operations (also the built-in providers) -------------------------------------- */

typedef struct {
    uint8_t *data;
    uint16_t w, h, stride;
    uint8_t fmt;
} giii_image_t;

giii_err_t giii_img_crop(const giii_frame_t *src, const giii_img_rect_t *r, giii_image_t *dst);
/* Nearest-neighbour resize (RGB565 or GRAY8). */
giii_err_t giii_img_resize(const giii_image_t *src, giii_image_t *dst);
/* quarter turns clockwise: 1, 2, 3 */
giii_err_t giii_img_rotate(const giii_image_t *src, uint8_t quarter, giii_image_t *dst);
giii_err_t giii_img_gray(const giii_image_t *src, giii_image_t *dst);

typedef struct {
    uint8_t r, g, b;    /* mean, 8-bit per channel */
    uint8_t hue_bucket; /* 0..11 (30 degrees each) of the mean, 255 = grey */
    uint8_t brightness; /* 0..255 */
} giii_color_stats_t;

giii_err_t giii_img_color_stats(const giii_image_t *src, const giii_img_rect_t *r,
                                giii_color_stats_t *out);
/* Uncompressed 24-bit BMP (so a photo can be saved without a codec). Returns bytes, 0 if cap is
 * short. */
size_t giii_img_bmp(const giii_image_t *src, uint8_t *out, size_t cap);
size_t giii_img_bmp_size(uint16_t w, uint16_t h);

typedef struct {
    const char *name;
    bool native;
    giii_err_t (*process)(void *ctx, const giii_image_t *in, giii_image_t *out);
    void *ctx;
} giii_img_provider_t;

#define GIII_IMG_MAX_PROVIDERS 8

typedef struct {
    const giii_img_provider_t *p[GIII_IMG_MAX_PROVIDERS];
    uint8_t n;
} giii_img_registry_t;

void giii_img_registry_init(giii_img_registry_t *r); /* registers "gray" */
giii_err_t giii_img_register(giii_img_registry_t *r, const giii_img_provider_t *p);
const giii_img_provider_t *giii_img_find(const giii_img_registry_t *r, const char *name);

/* --- recorded frames for host tests / the simulator ---------------------------------------- */

/* "GCF1" w h fmt count, then raw frames. */
size_t giii_camrec_header(uint8_t *out, size_t cap, uint16_t w, uint16_t h, uint8_t fmt,
                          uint16_t count);
/* Feeds every frame of a recording through giii_camera_frame_in (frames 1/fps apart). */
giii_err_t giii_camrec_replay(giii_camera_t *c, const uint8_t *rec, size_t len, int64_t t0_us,
                              uint8_t fps, uint16_t *frames);

#ifdef __cplusplus
}
#endif
