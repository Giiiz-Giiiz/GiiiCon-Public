#include <math.h>
#include <stdio.h>
#include <string.h>

#include "giii/audio/audio.h"

giii_err_t giii_capture_init(giii_capture_t *c, uint32_t hw_rate)
{
    if (c == NULL || hw_rate < 8000 || hw_rate > 96000) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(c, 0, sizeof(*c));
    c->rate = hw_rate;
    c->level_window = hw_rate / 20; /* 50 ms meter */
    for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
        c->c[i].owner = GIII_OWNER_NONE;
    }
    return GIII_OK;
}

giii_err_t giii_capture_open(giii_capture_t *c, giii_owner_t owner, uint8_t mode, uint32_t rate,
                             giii_aring_t *ring, int *out_client, char *why, size_t why_len)
{
    char tmp[1];
    if (why == NULL) {
        why = tmp;
        why_len = sizeof(tmp);
    }
    if (mode < GIII_CAPTURE_MIC1 || mode > GIII_CAPTURE_MONO || ring == NULL) {
        (void)snprintf(why, why_len, "unknown capture mode");
        return GIII_ERR_INVALID_ARG;
    }
    if (rate == 0 || rate > c->rate || c->rate % rate != 0 || c->rate / rate > 8) {
        (void)snprintf(why, why_len, "capture rate %u Hz is not hardware rate %u Hz / 1..8",
                       (unsigned)rate, (unsigned)c->rate);
        return GIII_ERR_UNSUPPORTED;
    }
    for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
        giii_capture_client_t *k = &c->c[i];
        if (!k->used) {
            memset(k, 0, sizeof(*k));
            k->used = true;
            k->owner = owner;
            k->mode = mode;
            k->rate = rate;
            k->decim = (uint8_t)(c->rate / rate);
            k->ring = ring;
            k->t0_us = -1;
            if (out_client != NULL) {
                *out_client = i;
            }
            return GIII_OK;
        }
    }
    (void)snprintf(why, why_len, "too many capture clients (max %d)", GIII_CAPTURE_MAX_CLIENTS);
    return GIII_ERR_BUSY;
}

void giii_capture_close(giii_capture_t *c, int client)
{
    if (client >= 0 && client < GIII_CAPTURE_MAX_CLIENTS) {
        memset(&c->c[client], 0, sizeof(c->c[client]));
        c->c[client].owner = GIII_OWNER_NONE;
    }
}

uint16_t giii_capture_close_owner(giii_capture_t *c, giii_owner_t owner)
{
    uint16_t n = 0;
    for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
        if (c->c[i].used && c->c[i].owner == owner) {
            giii_capture_close(c, i);
            n++;
        }
    }
    return n;
}

bool giii_capture_any(const giii_capture_t *c)
{
    for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
        if (c->c[i].used) {
            return true;
        }
    }
    return false;
}

const giii_capture_client_t *giii_capture_client(const giii_capture_t *c, int client)
{
    if (client < 0 || client >= GIII_CAPTURE_MAX_CLIENTS || !c->c[client].used) {
        return NULL;
    }
    return &c->c[client];
}

static uint32_t isqrt64(uint64_t v)
{
    uint64_t r = 0;
    uint64_t bit = 1ull << 62;
    while (bit > v) {
        bit >>= 2;
    }
    while (bit != 0) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

static void emit(giii_capture_client_t *k, int64_t t_frame_us)
{
    int16_t s[2];
    uint32_t n = 1;
    int32_t d = k->decim;
    switch (k->mode) {
    case GIII_CAPTURE_MIC1:
        s[0] = (int16_t)(k->sum[0] / d);
        break;
    case GIII_CAPTURE_MIC2:
        s[0] = (int16_t)(k->sum[1] / d);
        break;
    case GIII_CAPTURE_BOTH:
        s[0] = (int16_t)(k->sum[0] / d);
        s[1] = (int16_t)(k->sum[1] / d);
        n = 2;
        break;
    default:
        s[0] = (int16_t)((k->sum[0] + k->sum[1]) / (2 * d));
        break;
    }
    if (k->t0_us < 0) {
        k->t0_us = t_frame_us;
    }
    if (giii_aring_space(k->ring) < n) {
        k->overrun_frames++; /* the app is not reading fast enough */
        k->ring->overruns += n;
    } else {
        giii_aring_write(k->ring, s, n);
    }
    k->frames++;
    k->sum[0] = 0;
    k->sum[1] = 0;
    k->phase = 0;
}

void giii_capture_feed(giii_capture_t *c, const int16_t *frames, uint32_t n, uint32_t lost_before,
                       int64_t t_us)
{
    if (!c->started) {
        c->started = true;
        c->hw_t0_us = t_us;
    }
    if (lost_before > 0) {
        c->hw_lost += lost_before;
        c->hw_frames += lost_before;
        for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
            giii_capture_client_t *k = &c->c[i];
            if (k->used) {
                /* a partial decimation window would mix samples across the gap: drop it */
                k->lost_frames += (lost_before + k->phase) / k->decim;
                k->gaps++;
                k->phase = 0;
                k->sum[0] = 0;
                k->sum[1] = 0;
            }
        }
    }
    for (uint32_t f = 0; f < n; f++) {
        int16_t m1 = frames[(size_t)f * 2];
        int16_t m2 = frames[(size_t)f * 2 + 1];
        int32_t a1 = m1 < 0 ? -(int32_t)m1 : m1;
        int32_t a2 = m2 < 0 ? -(int32_t)m2 : m2;
        if (a1 > c->meter_peak[0]) {
            c->meter_peak[0] = a1;
        }
        if (a2 > c->meter_peak[1]) {
            c->meter_peak[1] = a2;
        }
        c->meter_sq[0] += (uint64_t)((int64_t)m1 * m1);
        c->meter_sq[1] += (uint64_t)((int64_t)m2 * m2);
        if (++c->meter_n >= c->level_window) {
            for (int k = 0; k < GIII_CAPTURE_MICS; k++) {
                c->level.peak[k] = (int16_t)(c->meter_peak[k] > 32767 ? 32767 : c->meter_peak[k]);
                uint32_t rms = isqrt64(c->meter_sq[k] / c->meter_n);
                c->level.rms[k] = (int16_t)(rms > 32767 ? 32767 : rms);
                c->meter_peak[k] = 0;
                c->meter_sq[k] = 0;
            }
            c->meter_n = 0;
        }
        int64_t tf = t_us + (int64_t)f * 1000000 / c->rate;
        for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
            giii_capture_client_t *k = &c->c[i];
            if (!k->used) {
                continue;
            }
            k->sum[0] += m1;
            k->sum[1] += m2;
            if (++k->phase >= k->decim) {
                emit(k, tf);
            }
        }
    }
    c->hw_frames += n;
}

giii_level_t giii_capture_level(const giii_capture_t *c)
{
    return c->level;
}

int32_t giii_level_dbfs100(int16_t linear)
{
    if (linear <= 0) {
        return -9600;
    }
    float db = 20.0f * log10f((float)linear / 32767.0f);
    return (int32_t)lrintf(db * 100.0f);
}
