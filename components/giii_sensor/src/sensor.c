#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/sensor/sensor.h"

#define G 9.80665f
#define RETRY_US (5 * 1000000LL)
#define CAL_MAGIC 0x4C414347u /* "GCAL" */

static giii_err_t say(char *why, size_t len, giii_err_t err, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return err;
}

static bool is_vec(uint8_t sensor)
{
    return sensor == GIII_SENSOR_ACCEL || sensor == GIII_SENSOR_GYRO || sensor == GIII_SENSOR_MAG;
}

/* --- geometry ---------------------------------------------------------------------- */

void giii_sensor_rotate(uint8_t rotation, float v[3])
{
    float x = v[0];
    float y = v[1];
    switch (rotation & 3u) {
    case 1: /* device turned a quarter clockwise: its left edge is now at the top */
        v[0] = y;
        v[1] = -x;
        break;
    case 2:
        v[0] = -x;
        v[1] = -y;
        break;
    case 3:
        v[0] = -y;
        v[1] = x;
        break;
    default:
        break;
    }
}

float giii_heading_deg(const float m[3], const float a[3])
{
    float roll = atan2f(a[1], a[2]);
    float pitch = atan2f(-a[0], sqrtf(a[1] * a[1] + a[2] * a[2]));
    float mx = m[0] * cosf(pitch) + m[2] * sinf(pitch);
    float my =
        m[0] * sinf(roll) * sinf(pitch) + m[1] * cosf(roll) - m[2] * sinf(roll) * cosf(pitch);
    float h = atan2f(-my, mx) * 57.2957795f;
    return h < 0 ? h + 360.0f : h;
}

/* --- auto brightness ------------------------------------------------------------------ */

void giii_autobright_default(giii_autobright_t *a)
{
    memset(a, 0, sizeof(*a));
    a->lux_dark = 5.0f;
    a->lux_bright = 2000.0f;
    a->min_level = 20;
    a->max_level = 255;
    a->smooth = 0.3f;
}

uint8_t giii_autobright_update(giii_autobright_t *a, float lux)
{
    if (!isfinite(lux) || lux < 0) {
        return a->level;
    }
    float t = 0.0f;
    if (lux > a->lux_dark) {
        t = logf(lux / a->lux_dark) / logf(a->lux_bright / a->lux_dark); /* eyes are logarithmic */
    }
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    float target = (float)a->min_level + (float)(a->max_level - a->min_level) * t;
    if (!a->primed) {
        a->filtered = target;
        a->primed = true;
    } else {
        a->filtered += a->smooth * (target - a->filtered);
    }
    int lv = (int)lrintf(a->filtered);
    if (abs(lv - (int)a->level) >= 3 || a->level == 0) { /* small flicker is not worth a change */
        a->level = (uint8_t)(lv < 1 ? 1 : (lv > 255 ? 255 : lv));
    }
    return a->level;
}

/* --- Mahony fusion ------------------------------------------------------------------- */

static void mahony_reset(void *st)
{
    giii_mahony_t *m = st;
    memset(m, 0, sizeof(*m));
    m->q[0] = 1.0f;
    m->kp = 1.0f;
    m->ki = 0.0f;
}

static void normalize(float *v, int n)
{
    float s = 0;
    for (int i = 0; i < n; i++) {
        s += v[i] * v[i];
    }
    if (s > 1e-12f) {
        float r = 1.0f / sqrtf(s);
        for (int i = 0; i < n; i++) {
            v[i] *= r;
        }
    }
}

static void mahony_update(void *st, const float acc[3], const float gyr[3], const float *mag,
                          float dt)
{
    giii_mahony_t *m = st;
    float *q = m->q;
    float gx = gyr[0], gy = gyr[1], gz = gyr[2];
    float a[3] = {acc[0], acc[1], acc[2]};
    if (a[0] != 0 || a[1] != 0 || a[2] != 0) {
        normalize(a, 3);
        /* estimated gravity direction */
        float vx = 2 * (q[1] * q[3] - q[0] * q[2]);
        float vy = 2 * (q[0] * q[1] + q[2] * q[3]);
        float vz = q[0] * q[0] - q[1] * q[1] - q[2] * q[2] + q[3] * q[3];
        float ex = a[1] * vz - a[2] * vy;
        float ey = a[2] * vx - a[0] * vz;
        float ez = a[0] * vy - a[1] * vx;
        if (mag != NULL) {
            float h[3] = {mag[0], mag[1], mag[2]};
            normalize(h, 3);
            /* reference direction of the flux in the earth frame */
            float hx =
                2 * (h[0] * (0.5f - q[2] * q[2] - q[3] * q[3]) +
                     h[1] * (q[1] * q[2] - q[0] * q[3]) + h[2] * (q[1] * q[3] + q[0] * q[2]));
            float hy = 2 * (h[0] * (q[1] * q[2] + q[0] * q[3]) +
                            h[1] * (0.5f - q[1] * q[1] - q[3] * q[3]) +
                            h[2] * (q[2] * q[3] - q[0] * q[1]));
            float bx = sqrtf(hx * hx + hy * hy);
            float bz =
                2 * (h[0] * (q[1] * q[3] - q[0] * q[2]) + h[1] * (q[2] * q[3] + q[0] * q[1]) +
                     h[2] * (0.5f - q[1] * q[1] - q[2] * q[2]));
            float wx =
                2 * (bx * (0.5f - q[2] * q[2] - q[3] * q[3]) + bz * (q[1] * q[3] - q[0] * q[2]));
            float wy = 2 * (bx * (q[1] * q[2] - q[0] * q[3]) + bz * (q[0] * q[1] + q[2] * q[3]));
            float wz =
                2 * (bx * (q[0] * q[2] + q[1] * q[3]) + bz * (0.5f - q[1] * q[1] - q[2] * q[2]));
            ex += h[1] * wz - h[2] * wy;
            ey += h[2] * wx - h[0] * wz;
            ez += h[0] * wy - h[1] * wx;
        }
        if (m->ki > 0) {
            m->ix += m->ki * ex * dt;
            m->iy += m->ki * ey * dt;
            m->iz += m->ki * ez * dt;
            gx += m->ix;
            gy += m->iy;
            gz += m->iz;
        }
        gx += m->kp * ex;
        gy += m->kp * ey;
        gz += m->kp * ez;
    }
    float half = 0.5f * dt;
    float q0 = q[0], q1 = q[1], q2 = q[2];
    q[0] += (-q1 * gx - q2 * gy - q[3] * gz) * half;
    q[1] += (q0 * gx + q2 * gz - q[3] * gy) * half;
    q[2] += (q0 * gy - q1 * gz + q[3] * gx) * half;
    q[3] += (q0 * gz + q1 * gy - q2 * gx) * half;
    normalize(q, 4);
}

static void mahony_get(const void *st, float q[4])
{
    memcpy(q, ((const giii_mahony_t *)st)->q, 4 * sizeof(float));
}

const giii_fusion_t giii_fusion_mahony = {.name = "mahony",
                                          .reset = mahony_reset,
                                          .update = mahony_update,
                                          .get = mahony_get,
                                          .state_size = sizeof(giii_mahony_t)};

/* --- service setup ----------------------------------------------------------------------- */

static void exit_hook(void *ctx, giii_owner_t owner)
{
    giii_sensors_owner_exit(ctx, owner);
}

static const giii_service_header_t k_ops = {.struct_size = sizeof(giii_service_header_t),
                                            .major = 1,
                                            .minor = 0,
                                            .maturity = GIII_MATURITY_EXPERIMENTAL};

giii_err_t giii_sensors_init(giii_sensors_t *s, const giii_sensors_config_t *cfg)
{
    if (s == NULL || cfg == NULL || cfg->hw.rate == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(s, 0, sizeof(*s));
    s->hw = cfg->hw;
    s->sup = cfg->sup;
    s->deliver = cfg->deliver;
    s->deliver_event = cfg->deliver_event;
    s->on_brightness = cfg->on_brightness;
    s->ctx = cfg->ctx;
    for (int i = 0; i < GIII_SENSOR_COUNT; i++) {
        s->axis[i] = (giii_axis_map_t){{0, 1, 2}, {1, 1, 1}};
    }
    giii_sensors_fusion(s, &giii_fusion_mahony);
    s->shake = (giii_shake_t){.threshold_ms2 = 1.5f * G,
                              .window_us = 800000,
                              .peaks = 3,
                              .cooldown_us = 1000000,
                              .last_event_us = INT64_MIN / 2};
    s->tilt = (giii_tiltdet_t){.enter_deg = 25.0f, .leave_deg = 15.0f};
    s->prox = (giii_proxdet_t){.near_counts = 600, .far_counts = 400};
    giii_autobright_default(&s->autob);
    for (int i = 0; i < GIII_SENSOR_MAX_SUBS; i++) {
        s->subs[i].owner = GIII_OWNER_NONE;
    }
    return GIII_OK;
}

giii_err_t giii_sensors_attach(giii_sensors_t *s)
{
    if (s->sup == NULL) {
        return GIII_ERR_STATE;
    }
    giii_service_desc_t d = {
        .name = "giii.sensor", .ops = &k_ops, .on_owner_exit = exit_hook, .ctx = s};
    return giii_registry_add(&s->sup->services, &d);
}

void giii_sensors_axis_map(giii_sensors_t *s, uint8_t sensor, const giii_axis_map_t *m)
{
    if (sensor < GIII_SENSOR_COUNT && m != NULL) {
        s->axis[sensor] = *m;
    }
}

void giii_sensors_rotation(giii_sensors_t *s, uint8_t rotation)
{
    s->rotation = rotation & 3u;
}

giii_err_t giii_sensors_fusion(giii_sensors_t *s, const giii_fusion_t *f)
{
    if (f == NULL || f->update == NULL || f->get == NULL || f->reset == NULL ||
        f->state_size > sizeof(s->fusion_state)) {
        return GIII_ERR_INVALID_ARG;
    }
    s->fusion = f;
    f->reset(s->fusion_state);
    s->fusion_last_us = 0;
    return GIII_OK;
}

giii_err_t giii_sensors_calibrate(giii_sensors_t *s, const giii_calib_t *c)
{
    if (c == NULL || c->sensor == 0 || c->sensor >= GIII_SENSOR_COUNT || !is_vec(c->sensor)) {
        return GIII_ERR_INVALID_ARG;
    }
    for (int i = 0; i < 3; i++) {
        if (!isfinite(c->offset[i]) || !isfinite(c->scale[i]) || c->scale[i] < 0.5f ||
            c->scale[i] > 2.0f) {
            return GIII_ERR_INVALID_ARG; /* implausible: refuse instead of distorting */
        }
    }
    s->st[c->sensor].cal = *c;
    s->st[c->sensor].calibrated = true;
    return GIII_OK;
}

bool giii_sensors_present(const giii_sensors_t *s, uint8_t sensor)
{
    if (sensor == GIII_SENSOR_ORIENTATION) {
        return s->hw.max_hz[GIII_SENSOR_ACCEL] > 0 && s->hw.max_hz[GIII_SENSOR_GYRO] > 0;
    }
    return sensor > 0 && sensor < GIII_SENSOR_COUNT && s->hw.max_hz[sensor] > 0;
}

/* --- rate aggregation ------------------------------------------------------------------ */

static uint16_t needed(const giii_sensors_t *s, uint8_t sensor)
{
    uint16_t hz = s->internal_hz[sensor];
    for (int i = 0; i < GIII_SENSOR_MAX_SUBS; i++) {
        const giii_sensor_sub_t *u = &s->subs[i];
        if (!u->used) {
            continue;
        }
        uint16_t w = 0;
        bool fused_input = u->sensor == GIII_SENSOR_ORIENTATION &&
                           (sensor == GIII_SENSOR_ACCEL || sensor == GIII_SENSOR_GYRO);
        if (u->sensor == sensor || fused_input) {
            w = u->want_hz;
        } else if (u->sensor == GIII_SENSOR_ORIENTATION && sensor == GIII_SENSOR_MAG) {
            w = u->want_hz < 25 ? u->want_hz : 25;
        } else if (u->sensor == 0) {
            if ((u->events & ((1u << GIII_SEV_SHAKE) | (1u << GIII_SEV_TILT) |
                              (1u << GIII_SEV_FACE_DOWN) | (1u << GIII_SEV_FACE_UP))) &&
                sensor == GIII_SENSOR_ACCEL) {
                w = 50;
            }
            if ((u->events & ((1u << GIII_SEV_PROX_NEAR) | (1u << GIII_SEV_PROX_FAR))) &&
                sensor == GIII_SENSOR_PROXIMITY) {
                w = 10;
            }
        }
        hz = w > hz ? w : hz;
    }
    if (sensor == GIII_SENSOR_LIGHT && s->autob_on && hz < 2) {
        hz = 2;
    }
    uint16_t max = s->hw.max_hz[sensor];
    return hz > max ? max : hz;
}

static void apply_rate(giii_sensors_t *s, uint8_t sensor)
{
    giii_sensor_state_t *st = &s->st[sensor];
    uint16_t hz = needed(s, sensor);
    if (st->quality == GIII_SQ_UNAVAILABLE && hz > 0) {
        return; /* failed: the retry in tick() brings it back */
    }
    if ((hz == 0 && !st->running) || (st->running && hz == st->actual_hz)) {
        return;
    }
    uint16_t actual = 0;
    giii_err_t err = s->hw.rate(s->hw.ctx, sensor, hz, &actual);
    if (err != GIII_OK && hz > 0) {
        st->quality = GIII_SQ_UNAVAILABLE;
        st->running = false;
        st->faults++;
        return;
    }
    st->running = hz > 0;
    st->actual_hz = hz > 0 ? actual : 0;
    if (!st->running) {
        st->last_us = 0;
    }
}

static void apply_all(giii_sensors_t *s)
{
    for (unsigned i = 1; i < GIII_SENSOR_ORIENTATION; i++) {
        apply_rate(s, (uint8_t)i);
    }
}

void giii_sensors_autobrightness(giii_sensors_t *s, bool on)
{
    s->autob_on = on;
    apply_rate(s, GIII_SENSOR_LIGHT);
}

void giii_sensors_proximity_thresholds(giii_sensors_t *s, uint16_t near_counts, uint16_t far_counts)
{
    if (far_counts < near_counts && near_counts <= 2047) {
        s->prox.near_counts = near_counts;
        s->prox.far_counts = far_counts;
    }
}

#define SUB_ID(gen, idx) ((uint16_t)(((unsigned)(gen) << 8) | (unsigned)((idx) + 1)))

static giii_sensor_sub_t *new_sub(giii_sensors_t *s, uint16_t *out)
{
    for (int i = 0; i < GIII_SENSOR_MAX_SUBS; i++) {
        giii_sensor_sub_t *u = &s->subs[i];
        if (!u->used) {
            uint8_t gen = (uint8_t)(u->gen == 255 ? 1 : u->gen + 1);
            memset(u, 0, sizeof(*u));
            u->used = true;
            u->gen = gen;
            *out = SUB_ID(gen, i);
            return u;
        }
    }
    return NULL;
}

giii_err_t giii_sensors_subscribe(giii_sensors_t *s, giii_owner_t owner, uint8_t sensor,
                                  uint16_t hz, uint8_t flags, uint16_t *out, char *why,
                                  size_t why_len)
{
    if (!giii_sensors_present(s, sensor)) {
        return say(why, why_len, GIII_ERR_UNSUPPORTED, "this device has no such sensor");
    }
    if (hz == 0 || hz > 1000 || (flags & (uint8_t) ~(GIII_SUB_SCREEN_FRAME | GIII_SUB_RAW))) {
        return say(why, why_len, GIII_ERR_INVALID_ARG, "rate must be 1..1000 Hz");
    }
    giii_sensor_sub_t *u = new_sub(s, out);
    if (u == NULL) {
        return say(why, why_len, GIII_ERR_BUSY, "too many sensor subscriptions");
    }
    u->owner = owner;
    u->sensor = sensor;
    u->want_hz = hz;
    u->flags = flags;
    if (sensor == GIII_SENSOR_ORIENTATION) {
        apply_rate(s, GIII_SENSOR_ACCEL);
        apply_rate(s, GIII_SENSOR_GYRO);
        apply_rate(s, GIII_SENSOR_MAG);
    } else {
        apply_rate(s, sensor);
    }
    return GIII_OK;
}

giii_err_t giii_sensors_subscribe_events(giii_sensors_t *s, giii_owner_t owner, uint8_t events,
                                         uint16_t *out)
{
    if (events == 0) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_sensor_sub_t *u = new_sub(s, out);
    if (u == NULL) {
        return GIII_ERR_BUSY;
    }
    u->owner = owner;
    u->events = events;
    apply_all(s);
    return GIII_OK;
}

static giii_sensor_sub_t *sub_of(giii_sensors_t *s, uint16_t id)
{
    unsigned i = id & 0xFFu;
    if (i == 0 || i > GIII_SENSOR_MAX_SUBS) {
        return NULL;
    }
    giii_sensor_sub_t *u = &s->subs[i - 1];
    return u->used && u->gen == (id >> 8) ? u : NULL;
}

giii_err_t giii_sensors_unsubscribe(giii_sensors_t *s, giii_owner_t owner, uint16_t id)
{
    giii_sensor_sub_t *u = sub_of(s, id);
    if (u == NULL || u->owner != owner) {
        return GIII_ERR_STALE_HANDLE;
    }
    u->used = false;
    apply_all(s); /* stop what nobody needs any more */
    return GIII_OK;
}

uint16_t giii_sensors_actual_hz(const giii_sensors_t *s, uint16_t id)
{
    const giii_sensor_sub_t *u = sub_of((giii_sensors_t *)s, id);
    if (u == NULL || u->sensor == 0) {
        return 0;
    }
    uint8_t base = u->sensor == GIII_SENSOR_ORIENTATION ? GIII_SENSOR_ACCEL : u->sensor;
    uint16_t a = s->st[base].actual_hz;
    return u->want_hz < a ? u->want_hz : a;
}

void giii_sensors_owner_exit(giii_sensors_t *s, giii_owner_t owner)
{
    for (int i = 0; i < GIII_SENSOR_MAX_SUBS; i++) {
        if (s->subs[i].used && s->subs[i].owner == owner) {
            s->subs[i].used = false;
        }
    }
    apply_all(s);
}

/* --- samples ------------------------------------------------------------------------------ */

static bool plausible(uint8_t sensor, const float v[4])
{
    for (int i = 0; i < 4; i++) {
        if (!isfinite(v[i])) {
            return false;
        }
    }
    float m2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    switch (sensor) {
    case GIII_SENSOR_ACCEL:
        return m2 < (17 * G) * (17 * G); /* the part saturates at 16 g */
    case GIII_SENSOR_GYRO:
        return m2 < 45.0f * 45.0f; /* ~2600 dps */
    case GIII_SENSOR_MAG:
        return m2 < 5000.0f * 5000.0f;
    case GIII_SENSOR_LIGHT:
        return v[0] >= 0 && v[0] < 200000.0f;
    case GIII_SENSOR_PROXIMITY:
        return v[0] >= 0 && v[0] <= 2047.0f;
    default:
        return true;
    }
}

static void emit_event(giii_sensors_t *s, uint8_t ev, int32_t value)
{
    for (int i = 0; i < GIII_SENSOR_MAX_SUBS; i++) {
        giii_sensor_sub_t *u = &s->subs[i];
        if (u->used && u->sensor == 0 && (u->events & (1u << ev)) && s->deliver_event != NULL) {
            s->deliver_event(s->ctx, u->owner, SUB_ID(u->gen, i), ev, value);
        }
    }
}

static void deliver_to_subs(giii_sensors_t *s, uint8_t sensor, const giii_sensor_sample_t *base,
                            const float raw[4], uint32_t missed)
{
    for (int i = 0; i < GIII_SENSOR_MAX_SUBS; i++) {
        giii_sensor_sub_t *u = &s->subs[i];
        if (!u->used || u->sensor != sensor) {
            continue;
        }
        u->missed += missed;
        int64_t period = 1000000 / (u->want_hz != 0 ? u->want_hz : 1);
        if (u->last_us != 0 && base->t_us - u->last_us < period * 9 / 10) {
            continue; /* decimated for this subscriber: not a miss */
        }
        giii_sensor_sample_t out = *base;
        if ((u->flags & GIII_SUB_RAW) && raw != NULL) {
            memcpy(out.v, raw, sizeof(out.v));
            out.flags |= GIII_SF_RAW;
        }
        if ((u->flags & GIII_SUB_SCREEN_FRAME) && is_vec(sensor)) {
            giii_sensor_rotate(s->rotation, out.v);
            out.flags |= GIII_SF_SCREEN;
        }
        out.missed = u->missed;
        u->missed = 0;
        u->last_us = base->t_us;
        if (s->deliver != NULL) {
            s->deliver(s->ctx, u->owner, SUB_ID(u->gen, i), &out);
        }
    }
}

static void detect_accel(giii_sensors_t *s, const float a[3], int64_t t)
{
    /* shake: several large deviations from 1 g within a short window */
    giii_shake_t *sh = &s->shake;
    float dev = fabsf(sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) - G);
    if (dev > sh->threshold_ms2 && !sh->above) {
        sh->above = true;
        if (sh->npeaks < 8) {
            sh->peak_t[sh->npeaks++] = t;
        }
        uint8_t k = 0;
        for (uint8_t i = 0; i < sh->npeaks; i++) {
            if (t - sh->peak_t[i] <= sh->window_us) {
                sh->peak_t[k++] = sh->peak_t[i];
            }
        }
        sh->npeaks = k;
        if (sh->npeaks >= sh->peaks && t - sh->last_event_us >= sh->cooldown_us) {
            sh->last_event_us = t;
            sh->npeaks = 0;
            emit_event(s, GIII_SEV_SHAKE, 0);
        }
    } else if (dev < sh->threshold_ms2 * 0.5f) {
        sh->above = false;
    }
    /* tilt and face up / down from the gravity direction, in the screen frame */
    float g[3] = {a[0], a[1], a[2]};
    giii_sensor_rotate(s->rotation, g);
    float n = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
    if (n < 0.5f * G || n > 1.5f * G) {
        return; /* moving: gravity cannot be told apart */
    }
    float sx = g[0] / n;
    float sy = g[1] / n;
    float enter = sinf(s->tilt.enter_deg * 0.0174533f);
    float leave = sinf(s->tilt.leave_deg * 0.0174533f);
    uint8_t st = s->tilt.state;
    uint8_t next = st;
    if (st == GIII_TILT_LEVEL) {
        if (sx < -enter) {
            next = GIII_TILT_RIGHT; /* right edge down: "up" points to the left */
        } else if (sx > enter) {
            next = GIII_TILT_LEFT;
        } else if (sy < -enter) {
            next = GIII_TILT_FORWARD;
        } else if (sy > enter) {
            next = GIII_TILT_BACK;
        }
    } else if (fabsf(sx) < leave && fabsf(sy) < leave) {
        next = GIII_TILT_LEVEL;
    }
    if (next != st) {
        s->tilt.state = next;
        emit_event(s, GIII_SEV_TILT, next);
    }
    float sz = g[2] / n;
    if (!s->tilt.face_down && sz < -0.8f) {
        s->tilt.face_down = true;
        emit_event(s, GIII_SEV_FACE_DOWN, 0);
    } else if (s->tilt.face_down && sz > 0.8f) {
        s->tilt.face_down = false;
        emit_event(s, GIII_SEV_FACE_UP, 0);
    }
}

static void fuse(giii_sensors_t *s, const float acc[3], int64_t t, uint32_t missed)
{
    if (!s->have_gyr) {
        return;
    }
    float dt = s->fusion_last_us != 0 ? (float)(t - s->fusion_last_us) * 1e-6f : 0.0f;
    s->fusion_last_us = t;
    if (dt <= 0 || dt > 0.5f) {
        return; /* first sample or after a long gap: just restart integrating */
    }
    const giii_sensor_state_t *mag = &s->st[GIII_SENSOR_MAG];
    /* only a fresh, trustworthy field helps; anything else would pull the heading */
    bool use_mag = mag->running && mag->samples > 0 && mag->quality == GIII_SQ_GOOD &&
                   t - mag->last_us < 500000;
    s->fusion->update(s->fusion_state, acc, s->gyr_last, use_mag ? mag->last : NULL, dt);
    giii_sensor_sample_t o = {.sensor = GIII_SENSOR_ORIENTATION,
                              .quality =
                                  use_mag ? GIII_SQ_GOOD : GIII_SQ_LOW, /* yaw drifts w/o mag */
                              .t_us = t};
    s->fusion->get(s->fusion_state, o.v);
    deliver_to_subs(s, GIII_SENSOR_ORIENTATION, &o, NULL, missed);
}

void giii_sensors_push(giii_sensors_t *s, uint8_t sensor, int64_t t, const float in[4],
                       uint8_t flags)
{
    if (sensor == 0 || sensor >= GIII_SENSOR_ORIENTATION) {
        return;
    }
    giii_sensor_state_t *st = &s->st[sensor];
    if (!st->running && !(flags & GIII_SF_SIMULATED)) {
        return; /* a late sample from a sensor we stopped */
    }
    float raw[4] = {in[0], in[1], in[2], in[3]};
    if (is_vec(sensor)) {
        const giii_axis_map_t *m = &s->axis[sensor];
        for (int i = 0; i < 3; i++) {
            int k = m->idx[i] >= 0 && m->idx[i] < 3 ? (int)m->idx[i] : i;
            raw[i] = in[k] * (float)m->sign[i];
        }
    }
    if (!plausible(sensor, raw)) {
        st->dropped_abnormal++; /* never delivered: one spike must not throw a game */
        return;
    }
    uint32_t missed = 0;
    if (st->last_us != 0 && st->actual_hz > 0) {
        int64_t period = 1000000 / st->actual_hz;
        int64_t gap = t - st->last_us;
        if (gap > period * 3 / 2) {
            missed = (uint32_t)((gap + period / 2) / period - 1);
            st->missed += missed;
        }
    }
    st->last_us = t;
    st->samples++;
    float v[4] = {raw[0], raw[1], raw[2], raw[3]};
    uint8_t q = GIII_SQ_GOOD;
    if (st->calibrated && is_vec(sensor)) {
        for (int i = 0; i < 3; i++) {
            v[i] = (v[i] - st->cal.offset[i]) * st->cal.scale[i];
        }
    }
    if (sensor == GIII_SENSOR_MAG) {
        float b = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (b < 15.0f || b > 100.0f) {
            q = GIII_SQ_UNRELIABLE; /* not the earth's field: a magnet or iron nearby */
        } else if (!st->calibrated) {
            q = GIII_SQ_LOW; /* the CoreS3 has a magnet in the case: uncalibrated headings are rough
                              */
        }
    }
    st->quality = q;
    memcpy(st->last, v, sizeof(st->last));
    giii_sensor_sample_t smp = {
        .sensor = sensor,
        .quality = q,
        .flags = (uint8_t)((flags & GIII_SF_SIMULATED) |
                           (st->calibrated || !is_vec(sensor) ? 0 : GIII_SF_RAW)),
        .t_us = t};
    memcpy(smp.v, v, sizeof(smp.v));
    deliver_to_subs(s, sensor, &smp, raw, missed);
    switch (sensor) {
    case GIII_SENSOR_ACCEL:
        detect_accel(s, v, t);
        fuse(s, v, t, missed);
        break;
    case GIII_SENSOR_GYRO:
        memcpy(s->gyr_last, v, sizeof(s->gyr_last));
        s->have_gyr = true;
        break;
    case GIII_SENSOR_PROXIMITY: {
        uint16_t c = (uint16_t)v[0];
        if ((!s->prox.known || !s->prox.near) && c >= s->prox.near_counts) {
            s->prox.near = true;
            s->prox.known = true;
            emit_event(s, GIII_SEV_PROX_NEAR, c);
        } else if ((!s->prox.known || s->prox.near) && c <= s->prox.far_counts) {
            s->prox.near = false;
            s->prox.known = true;
            emit_event(s, GIII_SEV_PROX_FAR, c);
        }
        break;
    }
    case GIII_SENSOR_LIGHT:
        if (s->autob_on) {
            uint8_t before = s->autob.level;
            uint8_t lv = giii_autobright_update(&s->autob, v[0]);
            if (lv != before && s->on_brightness != NULL) {
                s->on_brightness(s->ctx, lv);
            }
        }
        break;
    default:
        break;
    }
}

void giii_sensors_fault(giii_sensors_t *s, uint8_t sensor, giii_err_t err, int64_t now_us)
{
    (void)err;
    if (sensor == 0 || sensor >= GIII_SENSOR_ORIENTATION) {
        return;
    }
    giii_sensor_state_t *st = &s->st[sensor];
    bool first = st->quality != GIII_SQ_UNAVAILABLE;
    st->faults++;
    st->quality = GIII_SQ_UNAVAILABLE;
    st->retry_at_us = now_us + RETRY_US;
    if (st->running) {
        uint16_t a;
        (void)s->hw.rate(s->hw.ctx, sensor, 0, &a);
        st->running = false;
        st->last_us = 0;
    }
    if (first) {
        giii_sensor_sample_t smp = {
            .sensor = sensor, .quality = GIII_SQ_UNAVAILABLE, .t_us = now_us};
        for (int i = 0; i < GIII_SENSOR_MAX_SUBS; i++) {
            giii_sensor_sub_t *u = &s->subs[i];
            bool fused = u->sensor == GIII_SENSOR_ORIENTATION &&
                         (sensor == GIII_SENSOR_ACCEL || sensor == GIII_SENSOR_GYRO);
            if (u->used && (u->sensor == sensor || fused) && s->deliver != NULL) {
                giii_sensor_sample_t o = smp;
                o.sensor = u->sensor;
                s->deliver(s->ctx, u->owner, SUB_ID(u->gen, i), &o);
            }
        }
    }
}

void giii_sensors_tick(giii_sensors_t *s, int64_t now_us)
{
    for (unsigned i = 1; i < GIII_SENSOR_ORIENTATION; i++) {
        giii_sensor_state_t *st = &s->st[i];
        if (st->quality != GIII_SQ_UNAVAILABLE || now_us < st->retry_at_us) {
            continue;
        }
        uint16_t hz = needed(s, (uint8_t)i);
        if (hz == 0) {
            continue;
        }
        uint16_t actual = 0;
        if (s->hw.rate(s->hw.ctx, (uint8_t)i, hz, &actual) == GIII_OK) {
            st->quality = GIII_SQ_GOOD; /* until a sample says otherwise */
            st->running = true;
            st->actual_hz = actual;
        } else {
            st->retry_at_us = now_us + RETRY_US;
        }
    }
}

/* --- calibration records ------------------------------------------------------------------ */

bool giii_calib_exportable(const giii_calib_t *c, bool allow_device_specific)
{
    return c != NULL && c->magic == CAL_MAGIC && (!c->device_specific || allow_device_specific);
}

static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t) - (int32_t)(c & 1u));
        }
    }
    return ~c;
}

#define CAL_BYTES (4 + 1 + 1 + 1 + 1 + 8 + 8 + 24 + 4)

size_t giii_calib_save(const giii_calib_t *c, uint8_t *buf, size_t cap)
{
    if (cap < CAL_BYTES || c->magic != CAL_MAGIC) {
        return 0;
    }
    uint8_t *p = buf;
    memcpy(p, &c->magic, 4);
    p += 4;
    *p++ = c->version;
    *p++ = c->sensor;
    *p++ = c->quality;
    *p++ = c->device_specific ? 1 : 0;
    memcpy(p, c->device_id, 8);
    p += 8;
    memcpy(p, &c->created_epoch_s, 8);
    p += 8;
    memcpy(p, c->offset, 12);
    p += 12;
    memcpy(p, c->scale, 12);
    p += 12;
    uint32_t crc = crc32(buf, (size_t)(p - buf));
    memcpy(p, &crc, 4);
    return CAL_BYTES;
}

giii_err_t giii_calib_load(giii_calib_t *c, const uint8_t *buf, size_t len,
                           const uint8_t device_id[8])
{
    memset(c, 0, sizeof(*c));
    uint32_t crc;
    if (len != CAL_BYTES) {
        return GIII_ERR_CORRUPT;
    }
    memcpy(&crc, buf + len - 4, 4);
    if (crc != crc32(buf, len - 4)) {
        return GIII_ERR_CORRUPT;
    }
    const uint8_t *p = buf;
    memcpy(&c->magic, p, 4);
    p += 4;
    c->version = *p++;
    c->sensor = *p++;
    c->quality = *p++;
    c->device_specific = *p++ != 0;
    memcpy(c->device_id, p, 8);
    p += 8;
    memcpy(&c->created_epoch_s, p, 8);
    p += 8;
    memcpy(c->offset, p, 12);
    p += 12;
    memcpy(c->scale, p, 12);
    if (c->magic != CAL_MAGIC || c->version != 1) {
        return GIII_ERR_INCOMPATIBLE;
    }
    if (device_id != NULL && memcmp(c->device_id, device_id, 8) != 0) {
        return GIII_ERR_INCOMPATIBLE; /* measured on another unit: not valid here */
    }
    return GIII_OK;
}

/* --- record / replay -------------------------------------------------------------------- */

size_t giii_sensor_rec_append(uint8_t *buf, size_t cap, size_t used,
                              const giii_sensor_sample_t *smp)
{
    if (used + GIII_SENSOR_REC_BYTES > cap) {
        return 0;
    }
    uint8_t *p = buf + used;
    p[0] = smp->sensor;
    p[1] = smp->quality;
    memcpy(p + 2, &smp->t_us, 8);
    memcpy(p + 10, smp->v, 16);
    return GIII_SENSOR_REC_BYTES;
}

size_t giii_sensor_replay(giii_sensors_t *s, const uint8_t *buf, size_t len, int64_t t0_us)
{
    size_t n = 0;
    int64_t first = 0;
    for (size_t at = 0; at + GIII_SENSOR_REC_BYTES <= len; at += GIII_SENSOR_REC_BYTES) {
        int64_t t;
        float v[4];
        memcpy(&t, buf + at + 2, 8);
        memcpy(v, buf + at + 10, 16);
        if (n == 0) {
            first = t;
        }
        giii_sensors_push(s, buf[at], t0_us + (t - first), v, GIII_SF_SIMULATED);
        n++;
    }
    return n;
}

/* --- wizards --------------------------------------------------------------------------- */

void giii_wizard_start(giii_wizard_t *w, uint8_t sensor, uint32_t samples_needed,
                       const uint8_t device_id[8], int64_t epoch_s)
{
    memset(w, 0, sizeof(*w));
    w->sensor = sensor;
    w->needed = samples_needed != 0 ? samples_needed : 100;
    for (int i = 0; i < 3; i++) {
        w->min[i] = 1e9f;
        w->max[i] = -1e9f;
        w->result.scale[i] = 1.0f;
    }
    w->result.magic = CAL_MAGIC;
    w->result.version = 1;
    w->result.sensor = sensor;
    w->result.device_specific = true;
    if (device_id != NULL) {
        memcpy(w->result.device_id, device_id, 8);
    }
    w->result.created_epoch_s = epoch_s;
}

static bool still(const float acc[3], const float last[3])
{
    float n = sqrtf(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
    float d = fabsf(acc[0] - last[0]) + fabsf(acc[1] - last[1]) + fabsf(acc[2] - last[2]);
    return fabsf(n - G) < 0.6f && d < 0.5f;
}

uint8_t giii_wizard_feed(giii_wizard_t *w, const float v[3], const float acc[3])
{
    if (w->state == GIII_WIZ_DONE) {
        return GIII_WIZ_DONE;
    }
    switch (w->sensor) {
    case GIII_SENSOR_GYRO: {
        bool calm = acc != NULL && still(acc, w->n == 0 ? acc : w->last_acc) &&
                    sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) < 0.2f;
        if (acc != NULL) {
            memcpy(w->last_acc, acc, sizeof(w->last_acc));
        }
        if (!calm) {
            w->n = 0;
            memset(w->sum, 0, sizeof(w->sum));
            w->state = GIII_WIZ_MOVED;
            return w->state;
        }
        for (int i = 0; i < 3; i++) {
            w->sum[i] += v[i];
        }
        if (++w->n >= w->needed) {
            for (int i = 0; i < 3; i++) {
                w->result.offset[i] = (float)(w->sum[i] / w->n);
            }
            w->result.quality = GIII_SQ_GOOD;
            w->state = GIII_WIZ_DONE;
        } else {
            w->state = GIII_WIZ_COLLECTING;
        }
        return w->state;
    }
    case GIII_SENSOR_ACCEL: {
        int axis = 0;
        for (int i = 1; i < 3; i++) {
            if (fabsf(v[i]) > fabsf(v[axis])) {
                axis = i;
            }
        }
        int face = axis * 2 + (v[axis] < 0 ? 1 : 0);
        bool calm = still(v, w->n == 0 ? v : w->last_acc) && fabsf(v[axis]) > 0.85f * G;
        memcpy(w->last_acc, v, sizeof(w->last_acc));
        if (w->faces_done & (1u << face)) {
            w->state = GIII_WIZ_NEXT; /* this face is done: turn the unit */
            return w->state;
        }
        if (!calm) {
            w->n = 0;
            w->sum[0] = 0;
            w->state = GIII_WIZ_MOVED;
            return w->state;
        }
        w->sum[0] += v[axis];
        if (++w->n >= w->needed) {
            w->face_mean[face] = (float)(w->sum[0] / w->n);
            w->faces_done |= (uint8_t)(1u << face);
            w->n = 0;
            w->sum[0] = 0;
            w->state = GIII_WIZ_NEXT;
            if (w->faces_done == 0x3F) {
                for (int i = 0; i < 3; i++) {
                    float pos = w->face_mean[(size_t)i * 2];
                    float neg = w->face_mean[(size_t)i * 2 + 1];
                    w->result.offset[i] = (pos + neg) / 2.0f;
                    w->result.scale[i] = 2.0f * G / (pos - neg);
                }
                w->result.quality = GIII_SQ_GOOD;
                w->state = GIII_WIZ_DONE;
            }
        } else {
            w->state = GIII_WIZ_COLLECTING;
        }
        return w->state;
    }
    case GIII_SENSOR_MAG: {
        for (int i = 0; i < 3; i++) {
            w->min[i] = v[i] < w->min[i] ? v[i] : w->min[i];
            w->max[i] = v[i] > w->max[i] ? v[i] : w->max[i];
        }
        float c[3];
        for (int i = 0; i < 3; i++) {
            c[i] = (w->max[i] + w->min[i]) / 2.0f;
        }
        uint8_t oct =
            (uint8_t)((v[0] > c[0] ? 1 : 0) | (v[1] > c[1] ? 2 : 0) | (v[2] > c[2] ? 4 : 0));
        w->octants |= (uint8_t)(1u << oct);
        w->n++;
        if (w->n >= w->needed && w->octants == 0xFF) {
            float r[3];
            float avg = 0;
            for (int i = 0; i < 3; i++) {
                r[i] = (w->max[i] - w->min[i]) / 2.0f;
                avg += r[i] / 3.0f;
            }
            for (int i = 0; i < 3; i++) {
                w->result.offset[i] = c[i];
                w->result.scale[i] = r[i] > 1e-3f ? avg / r[i] : 1.0f;
            }
            /* a field far from the earth's means the magnet still dominates */
            w->result.quality = (avg > 15.0f && avg < 100.0f) ? GIII_SQ_GOOD : GIII_SQ_LOW;
            w->state = GIII_WIZ_DONE;
        } else {
            w->state = GIII_WIZ_COLLECTING;
        }
        return w->state;
    }
    default:
        return GIII_WIZ_DONE;
    }
}
