/*
 * Sensor service ("giii.sensor", #16).
 *
 * One owner per physical sensor; apps subscribe with the rate they would
 * like. The service runs each sensor at the highest rate anybody needs
 * (capped for I2C load / power), delivers decimated samples to each
 * subscriber with the rate they actually get and how many samples were
 * missed, and stops a sensor when nobody needs it.
 *
 * Units and frame: accel m/s^2, gyro rad/s, magnetic field uT, light lux,
 * proximity raw counts (+ near/far), orientation quaternion (w, x, y, z).
 * Device frame (Android-like): x right, y up along the screen in its natural
 * landscape orientation, z out of the screen. GIII_SUB_SCREEN_FRAME rotates
 * vectors with the display rotation (#13). How the chips are mounted is the
 * board's axis map (to be verified on hardware).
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
    GIII_SENSOR_ACCEL = 1,
    GIII_SENSOR_GYRO = 2,
    GIII_SENSOR_MAG = 3,
    GIII_SENSOR_LIGHT = 4,
    GIII_SENSOR_PROXIMITY = 5,
    GIII_SENSOR_ORIENTATION = 6, /* fused: needs accel + gyro (mag when trustworthy) */
    GIII_SENSOR_COUNT
} giii_sensor_t;

typedef enum {
    GIII_SQ_GOOD = 0,
    GIII_SQ_LOW = 1,        /* usable, less precise (e.g. magnetometer next to the CoreS3 magnet) */
    GIII_SQ_UNRELIABLE = 2, /* outside physical range / disturbed: do not trust */
    GIII_SQ_UNAVAILABLE = 3, /* the sensor failed or is missing */
} giii_sensor_quality_t;

#define GIII_SF_RAW 0x01       /* not calibrated */
#define GIII_SF_SIMULATED 0x02 /* replayed or simulator input */
#define GIII_SF_SCREEN 0x04    /* rotated into the screen frame */

typedef struct {
    uint8_t sensor;
    uint8_t quality;
    uint8_t flags;
    uint32_t missed; /* samples lost since the previous one delivered to this subscriber */
    int64_t t_us;
    float v[4];
} giii_sensor_sample_t;

typedef enum {
    GIII_SEV_SHAKE = 1,
    GIII_SEV_TILT = 2, /* value = giii_tilt_t */
    GIII_SEV_PROX_NEAR = 3,
    GIII_SEV_PROX_FAR = 4,
    GIII_SEV_FACE_DOWN = 5,
    GIII_SEV_FACE_UP = 6,
} giii_sensor_event_t;

typedef enum {
    GIII_TILT_LEVEL = 0,
    GIII_TILT_LEFT = 1,
    GIII_TILT_RIGHT = 2,
    GIII_TILT_FORWARD = 3, /* top edge away from the user */
    GIII_TILT_BACK = 4,
} giii_tilt_t;

/* --- providers ------------------------------------------------------------------- */

/* Fusion provider: exchangeable (Mahony is built in). */
typedef struct {
    const char *name;
    void (*reset)(void *state);
    /* mag may be NULL (not used / not trustworthy) */
    void (*update)(void *state, const float acc[3], const float gyr[3], const float *mag, float dt);
    void (*get)(const void *state, float q[4]);
    size_t state_size;
} giii_fusion_t;

typedef struct {
    float q[4];
    float ix, iy, iz; /* integral error */
    float kp, ki;
} giii_mahony_t;

extern const giii_fusion_t giii_fusion_mahony;

/* --- hardware ------------------------------------------------------------------------ */

typedef struct {
    /* Start / change rate (0 = stop). Returns the rate actually used. */
    giii_err_t (*rate)(void *ctx, uint8_t sensor, uint16_t hz, uint16_t *actual);
    void *ctx;
    uint16_t max_hz[GIII_SENSOR_COUNT]; /* 0 = sensor not present */
} giii_sensor_hw_t;

typedef struct {
    int8_t idx[3];  /* device axis i takes chip axis idx[i] */
    int8_t sign[3]; /* and multiplies by sign[i] (+1 / -1) */
} giii_axis_map_t;

/* --- calibration -------------------------------------------------------------------- */

typedef struct {
    uint32_t magic;
    uint8_t version;
    uint8_t sensor;
    uint8_t quality;      /* how good the wizard judged the result */
    bool device_specific; /* always true for measured values: not shared in profiles */
    uint8_t device_id[8]; /* the unit it was measured on (eFuse MAC) */
    int64_t created_epoch_s;
    float offset[3];
    float scale[3];
} giii_calib_t;

/* Profile export (#24) gets calibration only when explicitly allowed; never by default. */
bool giii_calib_exportable(const giii_calib_t *c, bool allow_device_specific);
size_t giii_calib_save(const giii_calib_t *c, uint8_t *buf, size_t cap);
giii_err_t giii_calib_load(giii_calib_t *c, const uint8_t *buf, size_t len,
                           const uint8_t device_id[8]);

/* --- service ------------------------------------------------------------------------- */

#define GIII_SENSOR_MAX_SUBS 16
#define GIII_SUB_SCREEN_FRAME 0x01
#define GIII_SUB_RAW 0x02

typedef struct {
    bool used;
    uint8_t gen;
    giii_owner_t owner;
    uint8_t sensor; /* or 0 for an event subscription */
    uint8_t events; /* bit per giii_sensor_event_t for event subscriptions */
    uint8_t flags;
    uint16_t want_hz;
    int64_t last_us;
    uint32_t missed;
} giii_sensor_sub_t;

typedef struct {
    bool running;
    uint16_t actual_hz;
    uint8_t quality;
    int64_t last_us;
    uint32_t samples, missed, dropped_abnormal, faults;
    int64_t retry_at_us;
    bool calibrated;
    giii_calib_t cal;
    float last[4];
} giii_sensor_state_t;

typedef struct {
    float threshold_ms2; /* deviation from 1 g */
    int64_t window_us;
    uint8_t peaks;
    int64_t cooldown_us;
    int64_t peak_t[8];
    uint8_t npeaks;
    bool above;
    int64_t last_event_us;
} giii_shake_t;

typedef struct {
    float enter_deg, leave_deg;
    uint8_t state;
    bool face_down;
} giii_tiltdet_t;

typedef struct {
    uint16_t near_counts, far_counts; /* hysteresis: near above near_counts, far below far_counts */
    bool near;
    bool known;
} giii_proxdet_t;

typedef struct {
    float lux_dark, lux_bright; /* curve end points */
    uint8_t min_level, max_level;
    float smooth; /* exponential smoothing factor per sample, 0..1 */
    float filtered;
    uint8_t level;
    bool primed;
} giii_autobright_t;

typedef struct giii_sensors giii_sensors_t;

struct giii_sensors {
    giii_sensor_hw_t hw;
    giii_supervisor_t *sup;
    void (*deliver)(void *ctx, giii_owner_t owner, uint16_t sub, const giii_sensor_sample_t *s);
    void (*deliver_event)(void *ctx, giii_owner_t owner, uint16_t sub, uint8_t ev, int32_t value);
    void *ctx;
    giii_sensor_sub_t subs[GIII_SENSOR_MAX_SUBS];
    giii_sensor_state_t st[GIII_SENSOR_COUNT];
    uint16_t internal_hz[GIII_SENSOR_COUNT]; /* what OS features need (auto-brightness, gestures) */
    giii_axis_map_t axis[GIII_SENSOR_COUNT];
    uint8_t rotation;
    const giii_fusion_t *fusion;
    float fusion_state[16]; /* provider state (float-aligned) */
    int64_t fusion_last_us;
    float gyr_last[3];
    bool have_gyr;
    giii_shake_t shake;
    giii_tiltdet_t tilt;
    giii_proxdet_t prox;
    giii_autobright_t autob;
    bool autob_on;
    void (*on_brightness)(void *ctx, uint8_t level);
};

typedef struct {
    giii_sensor_hw_t hw;
    giii_supervisor_t *sup;
    void (*deliver)(void *ctx, giii_owner_t owner, uint16_t sub, const giii_sensor_sample_t *s);
    void (*deliver_event)(void *ctx, giii_owner_t owner, uint16_t sub, uint8_t ev, int32_t value);
    void (*on_brightness)(void *ctx, uint8_t level);
    void *ctx;
} giii_sensors_config_t;

giii_err_t giii_sensors_init(giii_sensors_t *s, const giii_sensors_config_t *cfg);
giii_err_t giii_sensors_attach(giii_sensors_t *s);
void giii_sensors_axis_map(giii_sensors_t *s, uint8_t sensor, const giii_axis_map_t *m);
void giii_sensors_rotation(giii_sensors_t *s, uint8_t rotation);
giii_err_t giii_sensors_fusion(giii_sensors_t *s, const giii_fusion_t *f);
giii_err_t giii_sensors_calibrate(giii_sensors_t *s, const giii_calib_t *c);

/* What exists here, and at which rates. */
bool giii_sensors_present(const giii_sensors_t *s, uint8_t sensor);

giii_err_t giii_sensors_subscribe(giii_sensors_t *s, giii_owner_t owner, uint8_t sensor,
                                  uint16_t hz, uint8_t flags, uint16_t *out, char *why,
                                  size_t why_len);
giii_err_t giii_sensors_subscribe_events(giii_sensors_t *s, giii_owner_t owner, uint8_t events,
                                         uint16_t *out);
giii_err_t giii_sensors_unsubscribe(giii_sensors_t *s, giii_owner_t owner, uint16_t sub);
/* Rate this subscriber actually gets (<= what it asked for, or what the sensor can do). */
uint16_t giii_sensors_actual_hz(const giii_sensors_t *s, uint16_t sub);
void giii_sensors_owner_exit(giii_sensors_t *s, giii_owner_t owner);

/* OS features. */
void giii_sensors_autobrightness(giii_sensors_t *s, bool on);
void giii_sensors_proximity_thresholds(giii_sensors_t *s, uint16_t near_counts,
                                       uint16_t far_counts);

/* From the drivers (or replay / simulator with GIII_SF_SIMULATED). Values in chip axes. */
void giii_sensors_push(giii_sensors_t *s, uint8_t sensor, int64_t t_us, const float v[4],
                       uint8_t flags);
/* A driver failed: subscribers see UNAVAILABLE once; the service retries the sensor later. */
void giii_sensors_fault(giii_sensors_t *s, uint8_t sensor, giii_err_t err, int64_t now_us);
void giii_sensors_tick(giii_sensors_t *s, int64_t now_us);

/* Building blocks (exposed for tests and for providers). */
void giii_sensor_rotate(uint8_t rotation, float v[3]);
float giii_heading_deg(const float mag[3], const float acc[3]);
uint8_t giii_autobright_update(giii_autobright_t *a, float lux);
void giii_autobright_default(giii_autobright_t *a);

/* --- record / replay -------------------------------------------------------------- */

#define GIII_SENSOR_REC_BYTES 26

/* Appends one sample; returns bytes used, 0 if buf is full. */
size_t giii_sensor_rec_append(uint8_t *buf, size_t cap, size_t used, const giii_sensor_sample_t *s);
/* Replays a recording into the service (timestamps shifted to start at t0_us). */
size_t giii_sensor_replay(giii_sensors_t *s, const uint8_t *buf, size_t len, int64_t t0_us);

/* --- calibration wizards ------------------------------------------------------------- */

typedef enum {
    GIII_WIZ_COLLECTING = 0,
    GIII_WIZ_MOVED = 1, /* keep still: restarted */
    GIII_WIZ_NEXT = 2,  /* accel: turn to the next face */
    GIII_WIZ_DONE = 3,
} giii_wizard_state_t;

typedef struct {
    uint8_t sensor;
    uint8_t state;
    uint32_t n;
    uint32_t needed;
    double sum[3];
    float last_acc[3];
    /* accel: per face +x -x +y -y +z -z */
    uint8_t faces_done;
    float face_mean[6];
    /* mag */
    float min[3], max[3];
    uint8_t octants;
    giii_calib_t result;
} giii_wizard_t;

void giii_wizard_start(giii_wizard_t *w, uint8_t sensor, uint32_t samples_needed,
                       const uint8_t device_id[8], int64_t epoch_s);
/* Gyro wizard needs accel too (to tell that the unit is still). Returns giii_wizard_state_t. */
uint8_t giii_wizard_feed(giii_wizard_t *w, const float v[3], const float acc[3]);

#ifdef __cplusplus
}
#endif
