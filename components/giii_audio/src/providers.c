#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/audio/service.h"

static giii_err_t refuse(char *why, size_t len, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return GIII_ERR_UNSUPPORTED;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

giii_err_t giii_wav_parse(const uint8_t *data, size_t len, giii_wav_t *out, char *why,
                          size_t why_len)
{
    memset(out, 0, sizeof(*out));
    if (data == NULL || len < 12 || memcmp(data, "RIFF", 4) != 0 ||
        memcmp(data + 8, "WAVE", 4) != 0) {
        return refuse(why, why_len, "not a RIFF/WAVE file");
    }
    bool have_fmt = false;
    size_t at = 12;
    while (at + 8 <= len) {
        uint32_t size = le32(data + at + 4);
        const uint8_t *body = data + at + 8;
        if (size > len - at - 8) {
            return refuse(why, why_len, "chunk extends past the end of the file");
        }
        if (memcmp(data + at, "fmt ", 4) == 0) {
            if (size < 16) {
                return refuse(why, why_len, "fmt chunk too short");
            }
            uint16_t tag = le16(body);
            uint16_t ch = le16(body + 2);
            uint32_t rate = le32(body + 4);
            uint16_t bits = le16(body + 14);
            if (tag == 0xFFFE) {
                return refuse(why, why_len, "WAVE_FORMAT_EXTENSIBLE is not supported");
            }
            if (tag != 1) {
                return refuse(why, why_len, "only PCM is supported (format tag %u)", tag);
            }
            if (bits != 16) {
                return refuse(why, why_len, "only 16-bit samples are supported (got %u)", bits);
            }
            if (ch < 1 || ch > 2) {
                return refuse(why, why_len, "1 or 2 channels only (got %u)", ch);
            }
            if (rate < 4000 || rate > 96000) {
                return refuse(why, why_len, "sample rate %u Hz out of range", (unsigned)rate);
            }
            out->channels = (uint8_t)ch;
            out->rate = rate;
            have_fmt = true;
        } else if (memcmp(data + at, "data", 4) == 0) {
            if (!have_fmt) {
                return refuse(why, why_len, "data chunk before fmt chunk");
            }
            if (((uintptr_t)body & 1u) != 0) {
                return refuse(why, why_len, "sample data is not 2-byte aligned in memory");
            }
            out->pcm = (const int16_t *)(uintptr_t)body; /* alignment checked above */
            out->frames = size / (2u * out->channels);
            if (out->frames == 0) {
                return refuse(why, why_len, "no samples");
            }
            return GIII_OK;
        }
        at += 8 + (size_t)size + (size & 1u); /* chunks are padded to even sizes */
    }
    return refuse(why, why_len, have_fmt ? "no data chunk" : "no fmt chunk");
}

void giii_vad_init(giii_vad_t *v, int16_t threshold, uint32_t hangover)
{
    memset(v, 0, sizeof(*v));
    v->threshold = threshold;
    v->hangover = hangover;
}

bool giii_vad_feed(giii_vad_t *v, const int16_t *s, uint32_t n)
{
    if (n == 0) {
        return v->active;
    }
    uint64_t sq = 0;
    for (uint32_t i = 0; i < n; i++) {
        sq += (uint64_t)((int64_t)s[i] * s[i]);
    }
    uint64_t mean = sq / n;
    uint64_t th = (uint64_t)((int64_t)v->threshold * v->threshold);
    if (mean >= th) {
        v->active = true;
        v->quiet = 0;
    } else if (v->active) {
        v->quiet += n;
        if (v->quiet >= v->hangover) {
            v->active = false;
        }
    }
    return v->active;
}

uint32_t giii_resample_linear(const int16_t *in, uint32_t in_frames, uint32_t in_rate,
                              uint8_t channels, int16_t *out, uint32_t out_cap, uint32_t out_rate)
{
    if (in_frames == 0 || in_rate == 0 || out_rate == 0) {
        return 0;
    }
    uint64_t step = ((uint64_t)in_rate << 16) / out_rate;
    uint64_t pos = 0;
    uint32_t n = 0;
    while (n < out_cap) {
        uint64_t i = pos >> 16;
        if (i >= in_frames) {
            break;
        }
        uint32_t frac = (uint32_t)(pos & 0xFFFFu);
        uint64_t j = i + 1 < in_frames ? i + 1 : i;
        for (uint8_t c = 0; c < channels; c++) {
            int32_t a = in[i * channels + c];
            int32_t b = in[j * channels + c];
            out[(size_t)n * channels + c] = (int16_t)(a + (((int64_t)(b - a) * frac) >> 16));
        }
        n++;
        pos += step;
    }
    return n;
}

typedef struct {
    uint32_t (*run)(const int16_t *in, uint32_t in_frames, uint32_t in_rate, uint8_t channels,
                    int16_t *out, uint32_t out_cap, uint32_t out_rate);
} resampler_ops_t;

typedef struct {
    giii_err_t (*parse)(const uint8_t *data, size_t len, giii_wav_t *out, char *why,
                        size_t why_len);
} wav_ops_t;

typedef struct {
    void (*init)(giii_vad_t *v, int16_t threshold, uint32_t hangover);
    bool (*feed)(giii_vad_t *v, const int16_t *s, uint32_t n);
} vad_ops_t;

static const resampler_ops_t k_resampler = {giii_resample_linear};
static const wav_ops_t k_wav = {giii_wav_parse};
static const vad_ops_t k_vad = {giii_vad_init, giii_vad_feed};

const giii_audio_provider_t giii_provider_wav = {
    .name = "pcm-wav",
    .kind = GIII_PROV_DECODER,
    .native = true,
    .realtime_safe = false, /* decode ahead into a ring, never on the I2S task */
    .formats = "audio/wav;codec=pcm16",
    .ops = &k_wav,
};

const giii_audio_provider_t giii_provider_resample_linear = {
    .name = "resample-linear",
    .kind = GIII_PROV_RESAMPLER,
    .native = true,
    .realtime_safe = true,
    .formats = "pcm16",
    .ops = &k_resampler,
};

const giii_audio_provider_t giii_provider_vad_energy = {
    .name = "vad-energy",
    .kind = GIII_PROV_VAD,
    .native = true,
    .realtime_safe = true,
    .formats = "pcm16",
    .ops = &k_vad,
};
