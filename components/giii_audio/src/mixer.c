#include <string.h>

#include "giii/audio/audio.h"
#include "sine_table.h"

#define SINE_BITS 10
#define SINE_N (1u << SINE_BITS)

static int32_t frames_for_ms(const giii_mixer_t *m, uint32_t ms)
{
    uint64_t f = ((uint64_t)m->rate * ms) / 1000u;
    return f > 0x7FFFFFFF ? 0x7FFFFFFF : (int32_t)f;
}

giii_err_t giii_mix_init(giii_mixer_t *m, uint32_t rate, uint8_t out_channels, uint8_t max_voices,
                         uint16_t budget)
{
    if (m == NULL || rate < 8000 || rate > 96000 || (out_channels != 1 && out_channels != 2) ||
        max_voices == 0 || max_voices > GIII_MIX_MAX_VOICES) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(m, 0, sizeof(*m));
    m->rate = rate;
    m->out_channels = out_channels;
    m->max_voices = max_voices;
    m->budget = budget;
    m->master_q15 = GIII_Q15_ONE;
    m->limit_q15 = GIII_Q15_ONE;
    m->focus_owner = GIII_OWNER_NONE;
    m->duck_q15 = GIII_Q15_ONE;
    m->duck_cur_q15 = GIII_Q15_ONE;
    return GIII_OK;
}

static uint8_t cost_of(const giii_mixer_t *m, giii_voice_kind_t kind, uint32_t rate)
{
    if (kind == GIII_VOICE_SYNTH) {
        return GIII_MIX_COST_SYNTH;
    }
    uint8_t c = GIII_MIX_COST_SAMPLE; /* GIII_MIX_COST_STREAM is the same today */
    return (uint8_t)(c + (rate != m->rate ? GIII_MIX_COST_RESAMPLE : 0));
}

uint16_t giii_mix_capacity(const giii_mixer_t *m, giii_voice_kind_t kind, uint32_t rate)
{
    uint16_t free_slots = 0;
    for (uint8_t i = 0; i < m->max_voices; i++) {
        free_slots = (uint16_t)(free_slots + (m->v[i].used ? 0 : 1));
    }
    uint16_t by_budget = (uint16_t)((m->budget - m->used_budget) / cost_of(m, kind, rate));
    return by_budget < free_slots ? by_budget : free_slots;
}

static giii_voice_id_t id_of(const giii_mixer_t *m, const giii_voice_t *v)
{
    return (giii_voice_id_t)(((unsigned)v->gen << 5) | (unsigned)(v - m->v + 1));
}

static giii_voice_t *voice_of(giii_mixer_t *m, giii_voice_id_t id)
{
    unsigned idx = (id & 31u);
    if (idx == 0 || idx > m->max_voices) {
        return NULL;
    }
    giii_voice_t *v = &m->v[idx - 1];
    return v->used && v->gen == (uint8_t)(id >> 5) ? v : NULL;
}

static giii_err_t alloc_voice(giii_mixer_t *m, giii_owner_t owner, uint8_t category,
                              giii_voice_kind_t kind, uint32_t rate, giii_voice_t **out)
{
    if (category >= GIII_AUDIO_CATEGORY_COUNT) {
        return GIII_ERR_INVALID_ARG;
    }
    uint8_t cost = cost_of(m, kind, rate);
    if (m->used_budget + cost > m->budget) {
        return GIII_ERR_QUOTA;
    }
    for (uint8_t i = 0; i < m->max_voices; i++) {
        giii_voice_t *v = &m->v[i];
        if (!v->used) {
            uint8_t gen = (uint8_t)(v->gen == UINT8_MAX ? 1 : v->gen + 1);
            memset(v, 0, sizeof(*v));
            v->used = true;
            v->gen = gen;
            v->kind = (uint8_t)kind;
            v->category = category;
            v->owner = owner;
            v->rate = rate;
            v->gain_q15 = GIII_Q15_ONE;
            v->target_q15 = GIII_Q15_ONE;
            v->cost = cost;
            m->used_budget = (uint16_t)(m->used_budget + cost);
            *out = v;
            return GIII_OK;
        }
    }
    return GIII_ERR_QUOTA;
}

static void free_voice(giii_mixer_t *m, giii_voice_t *v)
{
    m->used_budget = (uint16_t)(m->used_budget - v->cost);
    uint8_t gen = v->gen;
    memset(v, 0, sizeof(*v));
    v->gen = gen; /* stale ids keep failing */
}

static uint32_t step_for(const giii_mixer_t *m, uint32_t src_rate)
{
    return (uint32_t)(((uint64_t)src_rate << 16) / m->rate);
}

giii_err_t giii_mix_stream(giii_mixer_t *m, giii_owner_t owner, uint8_t category, uint32_t rate,
                           uint8_t channels, giii_aring_t *ring, giii_voice_id_t *out)
{
    if (ring == NULL || (channels != 1 && channels != 2) || rate < 4000 || rate > 96000) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_voice_t *v;
    giii_err_t err = alloc_voice(m, owner, category, GIII_VOICE_STREAM, rate, &v);
    if (err != GIII_OK) {
        return err;
    }
    v->channels = channels;
    v->ring = ring;
    v->step_q16 = step_for(m, rate);
    *out = id_of(m, v);
    return GIII_OK;
}

giii_err_t giii_mix_sample(giii_mixer_t *m, giii_owner_t owner, uint8_t category,
                           const int16_t *pcm, uint32_t frames, uint32_t rate, uint8_t channels,
                           bool loop, giii_voice_id_t *out)
{
    if (pcm == NULL || frames == 0 || (channels != 1 && channels != 2) || rate < 4000 ||
        rate > 96000) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_voice_t *v;
    giii_err_t err = alloc_voice(m, owner, category, GIII_VOICE_SAMPLE, rate, &v);
    if (err != GIII_OK) {
        return err;
    }
    v->channels = channels;
    v->pcm = pcm;
    v->frames = frames;
    v->loop = loop;
    v->step_q16 = step_for(m, rate);
    *out = id_of(m, v);
    return GIII_OK;
}

static uint32_t phase_inc(const giii_mixer_t *m, uint32_t freq_mhz)
{
    /* 2^32 * f / rate, f in mHz */
    return (uint32_t)((((uint64_t)freq_mhz << 32) / 1000u) / m->rate);
}

giii_err_t giii_mix_synth(giii_mixer_t *m, giii_owner_t owner, uint8_t category, uint8_t wave,
                          uint32_t freq_mhz, const giii_adsr_t *env, giii_voice_id_t *out)
{
    if (wave < GIII_WAVE_SQUARE || wave > GIII_WAVE_NOISE || freq_mhz == 0 ||
        freq_mhz >= m->rate * 500u /* below Nyquist */ || env == NULL || env->sustain_q15 < 0) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_voice_t *v;
    giii_err_t err = alloc_voice(m, owner, category, GIII_VOICE_SYNTH, m->rate, &v);
    if (err != GIII_OK) {
        return err;
    }
    v->channels = 1;
    v->wave = wave;
    v->phase_inc = phase_inc(m, freq_mhz);
    v->noise = 0x12345678u ^ ((uint32_t)id_of(m, v) * 2654435761u);
    v->adsr = *env;
    v->env_stage = GIII_ENV_ATTACK;
    int32_t a = frames_for_ms(m, env->attack_ms);
    if (a == 0) {
        v->env_q15 = GIII_Q15_ONE;
        v->env_stage = GIII_ENV_DECAY;
    } else {
        v->env_step = GIII_Q15_ONE / a > 0 ? GIII_Q15_ONE / a : 1;
    }
    if (v->env_stage == GIII_ENV_DECAY) {
        int32_t d = frames_for_ms(m, env->decay_ms);
        v->env_step = d > 0 ? (GIII_Q15_ONE - env->sustain_q15) / d + 1 : GIII_Q15_ONE;
    }
    *out = id_of(m, v);
    return GIII_OK;
}

giii_err_t giii_mix_note_off(giii_mixer_t *m, giii_voice_id_t id)
{
    giii_voice_t *v = voice_of(m, id);
    if (v == NULL || v->kind != GIII_VOICE_SYNTH) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (v->env_stage != GIII_ENV_RELEASE && v->env_stage != GIII_ENV_DONE) {
        int32_t r = frames_for_ms(m, v->adsr.release_ms);
        v->env_stage = GIII_ENV_RELEASE;
        v->env_step = r > 0 ? v->env_q15 / r + 1 : GIII_Q15_ONE;
    }
    return GIII_OK;
}

giii_err_t giii_mix_stream_end(giii_mixer_t *m, giii_voice_id_t id)
{
    giii_voice_t *v = voice_of(m, id);
    if (v == NULL || v->kind != GIII_VOICE_STREAM) {
        return GIII_ERR_STALE_HANDLE;
    }
    v->ending = true;
    return GIII_OK;
}

static void start_fade(giii_mixer_t *m, giii_voice_t *v, int32_t target, uint32_t fade_ms)
{
    v->target_q15 = target;
    int32_t f = frames_for_ms(m, fade_ms);
    if (f == 0) {
        v->gain_q15 = target;
        v->gain_step = 0;
        return;
    }
    int32_t d = target - v->gain_q15;
    v->gain_step = d / f;
    if (v->gain_step == 0) {
        v->gain_step = d > 0 ? 1 : -1;
    }
}

giii_err_t giii_mix_gain(giii_mixer_t *m, giii_voice_id_t id, int32_t gain_q15, uint32_t fade_ms)
{
    giii_voice_t *v = voice_of(m, id);
    if (v == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (gain_q15 < 0 || gain_q15 > GIII_Q15_ONE) {
        return GIII_ERR_INVALID_ARG;
    }
    if (!v->stop_at_zero) {
        start_fade(m, v, gain_q15, fade_ms);
    }
    return GIII_OK;
}

giii_err_t giii_mix_pan(giii_mixer_t *m, giii_voice_id_t id, int16_t pan)
{
    giii_voice_t *v = voice_of(m, id);
    if (v == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (pan < -GIII_Q15_ONE) {
        pan = -GIII_Q15_ONE;
    }
    v->pan = pan;
    return GIII_OK;
}

giii_err_t giii_mix_mute(giii_mixer_t *m, giii_voice_id_t id, bool muted)
{
    giii_voice_t *v = voice_of(m, id);
    if (v == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    v->muted = muted;
    return GIII_OK;
}

giii_err_t giii_mix_stop(giii_mixer_t *m, giii_voice_id_t id, uint32_t fade_ms)
{
    giii_voice_t *v = voice_of(m, id);
    if (v == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (fade_ms == 0) {
        free_voice(m, v);
        return GIII_OK;
    }
    v->stop_at_zero = true;
    start_fade(m, v, 0, fade_ms);
    return GIII_OK;
}

uint16_t giii_mix_stop_owner(giii_mixer_t *m, giii_owner_t owner)
{
    uint16_t n = 0;
    for (uint8_t i = 0; i < m->max_voices; i++) {
        if (m->v[i].used && m->v[i].owner == owner) {
            free_voice(m, &m->v[i]);
            n++;
        }
    }
    if (m->focus_owner == owner) {
        giii_mix_focus(m, GIII_OWNER_NONE, GIII_Q15_ONE);
    }
    return n;
}

bool giii_mix_active(const giii_mixer_t *m, giii_voice_id_t id)
{
    return voice_of((giii_mixer_t *)m, id) != NULL;
}

const giii_voice_t *giii_mix_voice(const giii_mixer_t *m, giii_voice_id_t id)
{
    return voice_of((giii_mixer_t *)m, id);
}

uint16_t giii_mix_voices_of(const giii_mixer_t *m, giii_owner_t owner)
{
    uint16_t n = 0;
    for (uint8_t i = 0; i < m->max_voices; i++) {
        n = (uint16_t)(n + (m->v[i].used && m->v[i].owner == owner ? 1 : 0));
    }
    return n;
}

static int32_t clamp_q15(int32_t v)
{
    return v < 0 ? 0 : (v > GIII_Q15_ONE ? GIII_Q15_ONE : v);
}

void giii_mix_master(giii_mixer_t *m, int32_t master_q15)
{
    m->master_q15 = clamp_q15(master_q15);
}

void giii_mix_limit(giii_mixer_t *m, int32_t limit_q15)
{
    m->limit_q15 = clamp_q15(limit_q15);
}

void giii_mix_focus(giii_mixer_t *m, giii_owner_t owner, int32_t duck_q15)
{
    m->focus_owner = owner;
    m->duck_q15 = owner == GIII_OWNER_NONE ? GIII_Q15_ONE : clamp_q15(duck_q15);
}

void giii_mix_output(giii_mixer_t *m, bool on, uint32_t ramp_ms)
{
    m->output_on = on;
    int32_t f = frames_for_ms(m, ramp_ms);
    m->ramp_step = f > 0 ? GIII_Q15_ONE / f + 1 : GIII_Q15_ONE;
}

bool giii_mix_output_idle(const giii_mixer_t *m)
{
    return !m->output_on && m->ramp_q15 == 0;
}

/* --- rendering --------------------------------------------------------------- */

static bool next_frame(giii_voice_t *v, int16_t f[2])
{
    if (v->kind == GIII_VOICE_SAMPLE) {
        if (v->pos >= v->frames) {
            if (!v->loop) {
                return false;
            }
            v->pos = 0;
        }
        const int16_t *p = &v->pcm[(size_t)v->pos * v->channels];
        f[0] = p[0];
        f[1] = p[0];
        if (v->channels == 2) {
            f[1] = p[1];
        }
        v->pos++;
        return true;
    }
    /* stream */
    if (giii_aring_avail(v->ring) >= v->channels) {
        int16_t s[2] = {0, 0};
        giii_aring_read(v->ring, s, v->channels);
        f[0] = s[0];
        f[1] = s[0];
        if (v->channels == 2) {
            f[1] = s[1];
        }
        return true;
    }
    if (v->ending) {
        return false;
    }
    v->underruns++; /* no data in time: play silence, never wait */
    v->ring->underruns += v->channels;
    f[0] = 0;
    f[1] = 0;
    return true;
}

static int32_t osc(giii_voice_t *v)
{
    uint32_t ph = v->phase;
    uint32_t next = ph + v->phase_inc;
    v->phase = next;
    switch (v->wave) {
    case GIII_WAVE_SQUARE:
        return ph < 0x80000000u ? 32767 : -32767;
    case GIII_WAVE_SAW:
        return (int32_t)(ph >> 16) - 32767;
    case GIII_WAVE_TRIANGLE: {
        int32_t p = (int32_t)(ph >> 15); /* 0..131071 */
        return p < 65536 ? p - 32767 : 98303 - p;
    }
    case GIII_WAVE_SINE: {
        uint32_t idx = ph >> (32 - SINE_BITS);
        int32_t frac = (int32_t)((ph >> (16 - SINE_BITS)) & 0xFFFFu);
        int32_t a = k_sine[idx];
        int32_t b = k_sine[idx + 1];
        return a + (int32_t)(((int64_t)(b - a) * frac) >> 16);
    }
    default: /* noise, resampled at the note frequency (sample and hold) */
        if (next < ph) {
            uint32_t x = v->noise;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            v->noise = x;
        }
        return (int32_t)(int16_t)(v->noise >> 16);
    }
}

/* Envelope step; returns false once the release finished. */
static bool envelope(giii_mixer_t *m, giii_voice_t *v)
{
    switch (v->env_stage) {
    case GIII_ENV_ATTACK:
        v->env_q15 += v->env_step;
        if (v->env_q15 >= GIII_Q15_ONE) {
            v->env_q15 = GIII_Q15_ONE;
            v->env_stage = GIII_ENV_DECAY;
            int32_t d = frames_for_ms(m, v->adsr.decay_ms);
            v->env_step = d > 0 ? (GIII_Q15_ONE - v->adsr.sustain_q15) / d + 1 : GIII_Q15_ONE;
        }
        return true;
    case GIII_ENV_DECAY:
        v->env_q15 -= v->env_step;
        if (v->env_q15 <= v->adsr.sustain_q15) {
            v->env_q15 = v->adsr.sustain_q15;
            v->env_stage = GIII_ENV_SUSTAIN;
        }
        return true;
    case GIII_ENV_SUSTAIN:
        return v->env_q15 > 0; /* a zero sustain (pluck) ends after the decay */
    case GIII_ENV_RELEASE:
        v->env_q15 -= v->env_step;
        if (v->env_q15 <= 0) {
            v->env_q15 = 0;
            v->env_stage = GIII_ENV_DONE;
            return false;
        }
        return true;
    default:
        return false;
    }
}

static void render_voice(giii_mixer_t *m, giii_voice_t *v, uint32_t frames, int32_t duck)
{
    bool alive = true;
    int32_t catg =
        (v->owner != m->focus_owner && v->category != GIII_AUDIO_ALARM) ? duck : GIII_Q15_ONE;
    for (uint32_t i = 0; i < frames && alive; i++) {
        int32_t l;
        int32_t r;
        if (v->kind == GIII_VOICE_SYNTH) {
            int32_t s = osc(v);
            alive = envelope(m, v);
            s = (s * v->env_q15) >> 15;
            l = s;
            r = s;
        } else {
            if (!v->primed) {
                if (!next_frame(v, v->f0)) {
                    alive = false;
                    break;
                }
                if (!next_frame(v, v->f1)) {
                    memcpy(v->f1, v->f0, sizeof(v->f1));
                    v->draining = true;
                }
                v->primed = true;
            }
            int32_t fr = (int32_t)(v->frac_q16 & 0xFFFFu);
            l = v->f0[0] + (int32_t)(((int64_t)(v->f1[0] - v->f0[0]) * fr) >> 16);
            r = v->f0[1] + (int32_t)(((int64_t)(v->f1[1] - v->f0[1]) * fr) >> 16);
            v->frac_q16 += v->step_q16;
            while (v->frac_q16 >= 0x10000u && alive) {
                v->frac_q16 -= 0x10000u;
                if (v->draining) {
                    alive = false; /* the last source frame has been played */
                    break;
                }
                memcpy(v->f0, v->f1, sizeof(v->f0));
                if (!next_frame(v, v->f1)) {
                    memcpy(v->f1, v->f0, sizeof(v->f1)); /* hold the last frame once more */
                    v->draining = true;
                }
            }
        }
        /* gain ramp */
        if (v->gain_step != 0) {
            v->gain_q15 += v->gain_step;
            if ((v->gain_step > 0 && v->gain_q15 >= v->target_q15) ||
                (v->gain_step < 0 && v->gain_q15 <= v->target_q15)) {
                v->gain_q15 = v->target_q15;
                v->gain_step = 0;
            }
        }
        if (v->stop_at_zero && v->gain_q15 == 0) {
            alive = false;
        }
        if (v->muted) {
            continue;
        }
        int32_t g = (int32_t)(((int64_t)v->gain_q15 * catg) >> 15);
        l = (int32_t)(((int64_t)l * g) >> 15);
        r = (int32_t)(((int64_t)r * g) >> 15);
        if (m->out_channels == 1) {
            m->acc[i] += (l + r) / 2;
        } else {
            int32_t lg = v->pan > 0 ? GIII_Q15_ONE - v->pan : GIII_Q15_ONE;
            int32_t rg = v->pan < 0 ? GIII_Q15_ONE + v->pan : GIII_Q15_ONE;
            m->acc[(size_t)i * 2] += (l * lg) >> 15;
            m->acc[(size_t)i * 2 + 1] += (r * rg) >> 15;
        }
    }
    if (!alive) {
        free_voice(m, v);
    }
}

static void render_block(giii_mixer_t *m, int16_t *out, uint32_t frames)
{
    uint32_t n = frames * m->out_channels;
    memset(m->acc, 0, n * sizeof(int32_t));
    /* ducking moves in steps of 1/16 per block (~85 ms for a full swing at 48 kHz) */
    int32_t dstep = GIII_Q15_ONE / 16;
    if (m->duck_cur_q15 < m->duck_q15) {
        m->duck_cur_q15 =
            m->duck_cur_q15 + dstep > m->duck_q15 ? m->duck_q15 : m->duck_cur_q15 + dstep;
    } else if (m->duck_cur_q15 > m->duck_q15) {
        m->duck_cur_q15 =
            m->duck_cur_q15 - dstep < m->duck_q15 ? m->duck_q15 : m->duck_cur_q15 - dstep;
    }
    for (uint8_t i = 0; i < m->max_voices; i++) {
        giii_voice_t *v = &m->v[i];
        if (v->used && !v->paused) {
            render_voice(m, v, frames, m->duck_cur_q15);
        }
    }
    int32_t master = m->master_q15 < m->limit_q15 ? m->master_q15 : m->limit_q15;
    for (uint32_t f = 0; f < frames; f++) {
        if (m->output_on && m->ramp_q15 < GIII_Q15_ONE) {
            m->ramp_q15 = m->ramp_q15 + m->ramp_step > GIII_Q15_ONE ? GIII_Q15_ONE
                                                                    : m->ramp_q15 + m->ramp_step;
        } else if (!m->output_on && m->ramp_q15 > 0) {
            m->ramp_q15 = m->ramp_q15 - m->ramp_step < 0 ? 0 : m->ramp_q15 - m->ramp_step;
        }
        int32_t g = (int32_t)(((int64_t)master * m->ramp_q15) >> 15);
        for (uint32_t c = 0; c < m->out_channels; c++) {
            uint32_t k = f * m->out_channels + c;
            int64_t s = ((int64_t)m->acc[k] * g) >> 15;
            if (s > 32767) {
                s = 32767; /* saturate: wrap-around would be a loud click */
                m->clipped++;
            } else if (s < -32767) {
                s = -32767;
                m->clipped++;
            }
            out[k] = (int16_t)s;
        }
    }
    m->frames_rendered += frames;
}

void giii_mix_render(giii_mixer_t *m, int16_t *out, uint32_t frames)
{
    while (frames > 0) {
        uint32_t n = frames < GIII_MIX_BLOCK ? frames : GIII_MIX_BLOCK;
        render_block(m, out, n);
        out += (size_t)n * m->out_channels;
        frames -= n;
    }
}
