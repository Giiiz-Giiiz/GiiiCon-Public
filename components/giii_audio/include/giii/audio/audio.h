/*
 * Audio core (#14): lock-free rings, the output mixer and the capture
 * splitter. Pure C, no allocation, no I/O: the real-time path (I2S task)
 * only touches memory owned here, so it never waits on SD, network or a VM.
 *
 * Output: any number of voices up to a load budget — PCM streams fed through
 * a ring, in-memory samples, and synthesised notes (not a fixed 4-voice PSG).
 * Each voice has gain, pan, fade, mute and a category; the mixer applies
 * audio-focus ducking, a master volume with a hard upper limit, saturation
 * instead of wrap-around, and a start/stop ramp so the amplifier does not pop.
 *
 * Input: the two microphones arrive interleaved from the ADC. Clients get
 * mic 1, mic 2, both, or a mono mix, decimated to their rate, with level
 * meters, timestamps and an explicit count of frames lost to overruns.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- ring (single producer, single consumer) --------------------------------- */

typedef struct {
    int16_t *buf;
    uint32_t cap;       /* samples, power of two */
    uint32_t head;      /* written by the producer */
    uint32_t tail;      /* written by the consumer */
    uint32_t overruns;  /* samples the producer could not store */
    uint32_t underruns; /* samples the consumer wanted but did not get */
} giii_aring_t;

giii_err_t giii_aring_init(giii_aring_t *r, int16_t *buf, uint32_t cap);
uint32_t giii_aring_avail(const giii_aring_t *r);
uint32_t giii_aring_space(const giii_aring_t *r);
/* Writes what fits; the rest is counted as overrun. Returns samples written. */
uint32_t giii_aring_write(giii_aring_t *r, const int16_t *src, uint32_t n);
uint32_t giii_aring_read(giii_aring_t *r, int16_t *dst, uint32_t n);

/* --- mixer -------------------------------------------------------------------- */

#define GIII_MIX_MAX_VOICES 24
#define GIII_MIX_BLOCK 256 /* frames rendered per internal step */
#define GIII_Q15_ONE 32767

typedef enum {
    GIII_VOICE_STREAM = 1, /* PCM pushed by the app through a ring */
    GIII_VOICE_SAMPLE = 2, /* PCM in memory (effects, loops) */
    GIII_VOICE_SYNTH = 3,  /* oscillator + ADSR envelope */
} giii_voice_kind_t;

typedef enum {
    GIII_AUDIO_GAME = 0,
    GIII_AUDIO_MUSIC = 1,
    GIII_AUDIO_UI = 2,
    GIII_AUDIO_VOICE = 3, /* calls, voice chat */
    GIII_AUDIO_ALARM = 4, /* never ducked */
    GIII_AUDIO_CATEGORY_COUNT
} giii_audio_category_t;

typedef enum {
    GIII_WAVE_SQUARE = 1,
    GIII_WAVE_SAW = 2,
    GIII_WAVE_TRIANGLE = 3,
    GIII_WAVE_SINE = 4,
    GIII_WAVE_NOISE = 5,
} giii_wave_t;

typedef struct {
    uint16_t attack_ms, decay_ms, release_ms;
    int16_t sustain_q15; /* 0..32767 */
} giii_adsr_t;

typedef enum {
    GIII_ENV_ATTACK = 1,
    GIII_ENV_DECAY,
    GIII_ENV_SUSTAIN,
    GIII_ENV_RELEASE,
    GIII_ENV_DONE
} giii_env_stage_t;

typedef uint16_t giii_voice_id_t; /* generation << 5 | index + 1; 0 = invalid */

typedef struct {
    bool used;
    uint8_t kind;
    uint8_t category;
    uint8_t channels; /* source channels, 1 or 2 */
    uint8_t gen;
    giii_owner_t owner;
    uint32_t rate;
    uint32_t step_q16; /* source frames per output frame, Q16.16 */
    uint32_t frac_q16;
    int16_t f0[2], f1[2]; /* frames around the read position (linear interpolation) */
    bool primed;
    bool draining; /* source exhausted: the frame in f1 is the last one */
    /* stream */
    giii_aring_t *ring;
    bool ending;        /* producer finished: stop when the ring drains */
    uint32_t underruns; /* output frames that had no data (silence was played) */
    /* sample */
    const int16_t *pcm;
    uint32_t frames;
    uint32_t pos;
    bool loop;
    /* synth */
    uint8_t wave;
    uint32_t phase, phase_inc;
    uint32_t noise;
    giii_adsr_t adsr;
    uint8_t env_stage;
    int32_t env_q15;
    int32_t env_step; /* per frame, Q15 */
    /* gain */
    int32_t gain_q15, target_q15, gain_step;
    int16_t pan; /* -32767 left .. 32767 right */
    bool muted;
    bool paused;
    bool stop_at_zero;
    uint8_t cost;
} giii_voice_t;

typedef struct {
    uint32_t rate;
    uint8_t out_channels; /* 1 = mono speaker (CoreS3), 2 = stereo */
    uint8_t max_voices;
    uint16_t budget; /* load units available to voices */
    uint16_t used_budget;
    giii_voice_t v[GIII_MIX_MAX_VOICES];
    int32_t master_q15;
    int32_t limit_q15; /* hard upper bound on master (hearing / speaker protection) */
    /* focus: voices of other owners are ducked or silenced */
    giii_owner_t focus_owner;
    int32_t duck_q15;     /* gain applied to everyone else (0 = exclusive) */
    int32_t duck_cur_q15; /* ramped towards duck_q15 */
    /* output ramp against pops */
    int32_t ramp_q15;
    int32_t ramp_step;
    bool output_on;
    uint32_t clipped;
    uint64_t frames_rendered;
    int32_t acc[GIII_MIX_BLOCK * 2];
} giii_mixer_t;

/* Load units per voice kind; the budget is negotiated by the service. */
#define GIII_MIX_COST_SAMPLE 2
#define GIII_MIX_COST_SYNTH 2
#define GIII_MIX_COST_STREAM 2
#define GIII_MIX_COST_RESAMPLE 1 /* extra when the source rate differs */

giii_err_t giii_mix_init(giii_mixer_t *m, uint32_t rate, uint8_t out_channels, uint8_t max_voices,
                         uint16_t budget);
/* How many more voices of this kind fit right now (stream/sample at `rate`). */
uint16_t giii_mix_capacity(const giii_mixer_t *m, giii_voice_kind_t kind, uint32_t rate);

giii_err_t giii_mix_stream(giii_mixer_t *m, giii_owner_t owner, uint8_t category, uint32_t rate,
                           uint8_t channels, giii_aring_t *ring, giii_voice_id_t *out);
giii_err_t giii_mix_sample(giii_mixer_t *m, giii_owner_t owner, uint8_t category,
                           const int16_t *pcm, uint32_t frames, uint32_t rate, uint8_t channels,
                           bool loop, giii_voice_id_t *out);
/* freq_mhz: millihertz (440000 = A4), so tuning and slow LFO-like notes are exact. */
giii_err_t giii_mix_synth(giii_mixer_t *m, giii_owner_t owner, uint8_t category, uint8_t wave,
                          uint32_t freq_mhz, const giii_adsr_t *env, giii_voice_id_t *out);
giii_err_t giii_mix_note_off(giii_mixer_t *m, giii_voice_id_t id);
/* Stream producer is done: the voice ends when its ring is empty. */
giii_err_t giii_mix_stream_end(giii_mixer_t *m, giii_voice_id_t id);

giii_err_t giii_mix_gain(giii_mixer_t *m, giii_voice_id_t id, int32_t gain_q15, uint32_t fade_ms);
giii_err_t giii_mix_pan(giii_mixer_t *m, giii_voice_id_t id, int16_t pan);
giii_err_t giii_mix_mute(giii_mixer_t *m, giii_voice_id_t id, bool muted);
/* Fades to zero over fade_ms (0 = at once) and frees the voice. */
giii_err_t giii_mix_stop(giii_mixer_t *m, giii_voice_id_t id, uint32_t fade_ms);
/* Frees every voice of an owner at once (app stopped / crashed). Returns count. */
uint16_t giii_mix_stop_owner(giii_mixer_t *m, giii_owner_t owner);
bool giii_mix_active(const giii_mixer_t *m, giii_voice_id_t id);
const giii_voice_t *giii_mix_voice(const giii_mixer_t *m, giii_voice_id_t id);
uint16_t giii_mix_voices_of(const giii_mixer_t *m, giii_owner_t owner);

void giii_mix_master(giii_mixer_t *m, int32_t master_q15);
void giii_mix_limit(giii_mixer_t *m, int32_t limit_q15);
/* duck_q15 = GIII_Q15_ONE: no ducking; 0: others are silent. ALARM is never ducked. */
void giii_mix_focus(giii_mixer_t *m, giii_owner_t owner, int32_t duck_q15);

/* Output ramp: begin before enabling the amplifier stream, end before powering it off. */
void giii_mix_output(giii_mixer_t *m, bool on, uint32_t ramp_ms);
/* True once the stop ramp finished (safe to cut the amplifier without a click). */
bool giii_mix_output_idle(const giii_mixer_t *m);

/* Renders frames * out_channels interleaved samples. Never blocks. */
void giii_mix_render(giii_mixer_t *m, int16_t *out, uint32_t frames);

/* --- capture ------------------------------------------------------------------ */

#define GIII_CAPTURE_MAX_CLIENTS 4
#define GIII_CAPTURE_MICS 2

typedef enum {
    GIII_CAPTURE_MIC1 = 1,
    GIII_CAPTURE_MIC2 = 2,
    GIII_CAPTURE_BOTH = 3, /* interleaved mic1, mic2 */
    GIII_CAPTURE_MONO = 4, /* (mic1 + mic2) / 2 */
} giii_capture_mode_t;

typedef struct {
    bool used;
    giii_owner_t owner;
    uint8_t mode;
    uint8_t decim;  /* hardware rate / client rate */
    uint8_t phase;  /* position inside the decimation window */
    int32_t sum[2]; /* decimation accumulators */
    giii_aring_t *ring;
    uint64_t frames;         /* frames delivered (at the client rate) */
    uint64_t lost_frames;    /* lost before the client (hardware overrun), client rate */
    uint32_t gaps;           /* number of discontinuities */
    uint32_t overrun_frames; /* the client's ring was full */
    int64_t t0_us;           /* timestamp of the client's first frame */
    uint32_t rate;
} giii_capture_client_t;

typedef struct {
    int16_t peak[GIII_CAPTURE_MICS];
    int16_t rms[GIII_CAPTURE_MICS];
} giii_level_t;

typedef struct {
    uint32_t rate; /* hardware rate */
    giii_capture_client_t c[GIII_CAPTURE_MAX_CLIENTS];
    uint64_t hw_frames; /* frames received + lost */
    uint64_t hw_lost;
    int64_t hw_t0_us;
    bool started;
    giii_level_t level;
    uint32_t level_window; /* frames per meter update */
    uint32_t meter_n;
    int32_t meter_peak[GIII_CAPTURE_MICS];
    uint64_t meter_sq[GIII_CAPTURE_MICS];
} giii_capture_t;

giii_err_t giii_capture_init(giii_capture_t *c, uint32_t hw_rate);
giii_err_t giii_capture_open(giii_capture_t *c, giii_owner_t owner, uint8_t mode, uint32_t rate,
                             giii_aring_t *ring, int *out_client, char *why, size_t why_len);
void giii_capture_close(giii_capture_t *c, int client);
uint16_t giii_capture_close_owner(giii_capture_t *c, giii_owner_t owner);
bool giii_capture_any(const giii_capture_t *c);
/*
 * Called by the I2S task with interleaved mic1/mic2 frames. lost_before is
 * the number of frames the driver dropped right before this block (DMA
 * overrun); t_us is when the first frame of the block was sampled.
 */
void giii_capture_feed(giii_capture_t *c, const int16_t *frames, uint32_t n, uint32_t lost_before,
                       int64_t t_us);
const giii_capture_client_t *giii_capture_client(const giii_capture_t *c, int client);
/* Peak and RMS of each mic over the last meter window (linear, 0..32767). */
giii_level_t giii_capture_level(const giii_capture_t *c);
/* Level in hundredths of dBFS (-9600 for silence), for meters. */
int32_t giii_level_dbfs100(int16_t linear);

#ifdef __cplusplus
}
#endif
