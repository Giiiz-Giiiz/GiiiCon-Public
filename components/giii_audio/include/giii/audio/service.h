/*
 * Audio service ("giii.audio", #14): the one owner of the speaker path
 * (AW88298) and the microphone path (ES7210) on the shared I2S bus.
 *
 * - Apps play samples, streams and synth notes through the mixer; load is
 *   negotiated (giii_audio_capacity) instead of a fixed voice count.
 * - Recording needs GIII_PERM_MICROPHONE, shows a privacy indicator while
 *   any capture runs, stops on revoke, app exit, crash, or screen-off unless
 *   the app explicitly asked to keep recording (and may run in background).
 * - Everything an app opened is reclaimed when it exits (supervisor hook).
 * - The real-time side (I2S task) calls giii_audio_render / _capture_feed only;
 *   the OS task does power sequencing in giii_audio_tick, never the I2S task.
 */
#pragma once

#include "giii/audio/audio.h"
#include "giii/core/supervisor.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_CAPTURE_BACKGROUND 0x01 /* keep recording when the app is not in front */
#define GIII_CAPTURE_SCREEN_OFF 0x02 /* keep recording with the screen off */

typedef enum {
    GIII_FOCUS_DUCK = 1,      /* others play at 25 % (navigation prompt, voice chat) */
    GIII_FOCUS_EXCLUSIVE = 2, /* others are silent (call, recorder monitoring) */
} giii_audio_focus_t;

typedef struct {
    uint32_t rate;        /* shared I2S rate (output and input use one clock) */
    uint8_t out_channels; /* 1: the CoreS3 has one speaker */
    uint8_t max_voices;
    uint16_t budget;            /* mixer load units (see GIII_MIX_COST_*) */
    int32_t volume_limit_q15;   /* hard cap of the master volume */
    uint32_t ramp_ms;           /* start/stop ramp against pops */
    int64_t output_idle_off_us; /* power the amplifier down after this much silence */
    giii_err_t (*output_power)(void *ctx, bool on);
    giii_err_t (*input_power)(void *ctx, bool on);
    void (*mic_indicator)(void *ctx, bool in_use);
    void (*lock)(void *ctx); /* excludes the I2S task while voices change */
    void (*unlock)(void *ctx);
    void *ctx;
} giii_audio_config_t;

typedef struct {
    bool used;
    giii_owner_t owner;
    uint8_t flags;
    int client;
} giii_audio_session_t;

typedef enum {
    GIII_PROV_DECODER = 1,
    GIII_PROV_RESAMPLER = 2,
    GIII_PROV_VAD = 3,
    GIII_PROV_EFFECT = 4,
    GIII_PROV_ECHO_CANCEL = 5,
} giii_provider_kind_t;

typedef struct {
    const char *name;
    uint8_t kind;        /* giii_provider_kind_t */
    bool native;         /* runs as native service code, not in the app's VM */
    bool realtime_safe;  /* may run on the I2S task (bounded time, no I/O, no allocation) */
    const char *formats; /* e.g. "audio/wav;codec=pcm16" */
    const void *ops;     /* kind-specific function table */
} giii_audio_provider_t;

#define GIII_AUDIO_MAX_PROVIDERS 8

typedef struct {
    uint32_t out_rate;
    uint8_t out_channels;
    uint8_t out_bits;
    uint32_t source_rates[8]; /* accepted stream/sample rates (resampled to out_rate) */
    uint8_t nsource_rates;
    uint8_t source_channels_max;
    uint32_t in_hw_rate;
    uint8_t in_bits;
    uint8_t mics;
    uint32_t in_rates[8]; /* capture rates (hardware rate / 1..8) */
    uint8_t nin_rates;
    bool full_duplex;          /* designed for it */
    bool full_duplex_measured; /* false until recorded on hardware (#14 acceptance) */
    bool echo_cancel;          /* only true when an echo-cancel provider is registered */
} giii_audio_formats_t;

typedef struct {
    uint32_t captures_stopped_revoke;
    uint32_t captures_stopped_exit;
    uint32_t captures_stopped_screen;
    uint32_t voices_reclaimed;
    uint32_t power_cycles;
} giii_audio_stats_t;

typedef struct {
    giii_service_header_t hdr;
} giii_audio_ops_t;

typedef struct giii_audio {
    giii_audio_config_t cfg;
    giii_supervisor_t *sup;
    giii_mixer_t mix;
    giii_capture_t cap;
    giii_audio_session_t sessions[GIII_CAPTURE_MAX_CLIENTS];
    bool out_powered;
    bool in_powered;
    bool mic_shown;
    bool screen_off;
    giii_owner_t foreground;
    int64_t silent_since_us;
    const giii_audio_provider_t *providers[GIII_AUDIO_MAX_PROVIDERS];
    uint8_t nproviders;
    giii_audio_ops_t ops;
    giii_audio_stats_t stats;
} giii_audio_t;

giii_err_t giii_audio_init(giii_audio_t *a, const giii_audio_config_t *cfg);
/* Registers "giii.audio" with the supervisor: exit / revoke hooks and permission checks. */
giii_err_t giii_audio_attach(giii_audio_t *a, giii_supervisor_t *sup);

/* --- output --- */
uint16_t giii_audio_capacity(const giii_audio_t *a, giii_voice_kind_t kind, uint32_t rate);
giii_err_t giii_audio_play_sample(giii_audio_t *a, giii_owner_t owner, uint8_t category,
                                  const int16_t *pcm, uint32_t frames, uint32_t rate,
                                  uint8_t channels, bool loop, giii_voice_id_t *out);
giii_err_t giii_audio_open_stream(giii_audio_t *a, giii_owner_t owner, uint8_t category,
                                  uint32_t rate, uint8_t channels, giii_aring_t *ring,
                                  giii_voice_id_t *out);
giii_err_t giii_audio_note(giii_audio_t *a, giii_owner_t owner, uint8_t category, uint8_t wave,
                           uint32_t freq_mhz, const giii_adsr_t *env, giii_voice_id_t *out);
/* Gain / pan / mute / stop on a voice the owner holds (others are refused). */
giii_err_t giii_audio_voice_gain(giii_audio_t *a, giii_owner_t owner, giii_voice_id_t id,
                                 int32_t gain_q15, uint32_t fade_ms);
giii_err_t giii_audio_voice_stop(giii_audio_t *a, giii_owner_t owner, giii_voice_id_t id,
                                 uint32_t fade_ms);
giii_err_t giii_audio_note_off(giii_audio_t *a, giii_owner_t owner, giii_voice_id_t id);
giii_err_t giii_audio_stream_end(giii_audio_t *a, giii_owner_t owner, giii_voice_id_t id);
void giii_audio_volume(giii_audio_t *a, int32_t master_q15);

giii_err_t giii_audio_focus(giii_audio_t *a, giii_owner_t owner, giii_audio_focus_t mode);
void giii_audio_focus_release(giii_audio_t *a, giii_owner_t owner);
/* Foreground changed: voices of background apps without GIII_PERM_BACKGROUND pause. */
void giii_audio_set_foreground(giii_audio_t *a, giii_owner_t owner);

/* --- input --- */
giii_err_t giii_audio_capture_open(giii_audio_t *a, giii_owner_t owner, uint8_t mode, uint32_t rate,
                                   giii_aring_t *ring, uint8_t flags, int *out_session, char *why,
                                   size_t why_len);
giii_err_t giii_audio_capture_close(giii_audio_t *a, giii_owner_t owner, int session);
const giii_capture_client_t *giii_audio_capture_info(const giii_audio_t *a, int session);
bool giii_audio_mic_in_use(const giii_audio_t *a);
void giii_audio_screen(giii_audio_t *a, bool off);

/* --- lifecycle hooks (also wired through giii_audio_attach) --- */
void giii_audio_owner_exit(giii_audio_t *a, giii_owner_t owner);
void giii_audio_permission_revoked(giii_audio_t *a, giii_owner_t owner, uint32_t perms);

/* --- formats / providers --- */
void giii_audio_formats(const giii_audio_t *a, giii_audio_formats_t *out);
/* dir 0 = output source, 1 = capture. Unsupported combinations come with a reason. */
giii_err_t giii_audio_check_format(const giii_audio_t *a, int dir, uint32_t rate, uint8_t channels,
                                   uint8_t bits, char *why, size_t why_len);
giii_err_t giii_audio_add_provider(giii_audio_t *a, const giii_audio_provider_t *p);
const giii_audio_provider_t *giii_audio_find_provider(const giii_audio_t *a, uint8_t kind,
                                                      const char *name);

/* --- real-time side (I2S task) and housekeeping (OS task) --- */
void giii_audio_render(giii_audio_t *a, int16_t *out, uint32_t frames);
void giii_audio_capture_feed(giii_audio_t *a, const int16_t *frames, uint32_t n,
                             uint32_t lost_before, int64_t t_us);
void giii_audio_tick(giii_audio_t *a, int64_t now_us);

/* --- built-in providers --- */
typedef struct {
    const int16_t *pcm; /* points into the file; must be 2-byte aligned */
    uint32_t frames;
    uint32_t rate;
    uint8_t channels;
} giii_wav_t;

/* RIFF/WAVE, PCM 16-bit, 1-2 channels, 4..96 kHz. Anything else is refused with a reason. */
giii_err_t giii_wav_parse(const uint8_t *data, size_t len, giii_wav_t *out, char *why,
                          size_t why_len);

typedef struct {
    int16_t threshold; /* RMS above this counts as voice */
    uint32_t hangover; /* samples to stay active after the level drops */
    uint32_t quiet;
    bool active;
} giii_vad_t;

void giii_vad_init(giii_vad_t *v, int16_t threshold, uint32_t hangover);
/* Feeds a block, returns whether voice is active after it. */
bool giii_vad_feed(giii_vad_t *v, const int16_t *s, uint32_t n);

/* Offline linear resampler (decode-time conversion); interleaved when channels == 2. */
uint32_t giii_resample_linear(const int16_t *in, uint32_t in_frames, uint32_t in_rate,
                              uint8_t channels, int16_t *out, uint32_t out_cap, uint32_t out_rate);

extern const giii_audio_provider_t giii_provider_wav;
extern const giii_audio_provider_t giii_provider_vad_energy;
extern const giii_audio_provider_t giii_provider_resample_linear;

#ifdef __cplusplus
}
#endif
