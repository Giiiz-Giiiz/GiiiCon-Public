#include <math.h>
#include <stdlib.h>

#include "giii/audio/audio.h"
#include "giii/audio/codecs.h"
#include "giii/audio/service.h"
#include "giii/hal/i2c.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii_test.h"

#define RATE 48000
#define OWNER_A ((giii_owner_t)7)
#define OWNER_B ((giii_owner_t)8)

static giii_mixer_t s_m;
static int16_t s_out[RATE * 2];

static int16_t absmax(const int16_t *s, uint32_t n)
{
    int32_t m = 0;
    for (uint32_t i = 0; i < n; i++) {
        int32_t v = s[i] < 0 ? -s[i] : s[i];
        m = v > m ? v : m;
    }
    return (int16_t)m;
}

static void mixer(uint8_t channels, uint16_t budget)
{
    CHECK(giii_mix_init(&s_m, RATE, channels, 16, budget) == GIII_OK);
    giii_mix_output(&s_m, true, 0); /* no ramp: exact values in tests */
}

/* --- ring -------------------------------------------------------------------- */

static void test_ring(void)
{
    int16_t buf[8];
    giii_aring_t r;
    CHECK(giii_aring_init(&r, buf, 6) == GIII_ERR_INVALID_ARG);
    CHECK(giii_aring_init(&r, buf, 8) == GIII_OK);
    int16_t in[12];
    for (int i = 0; i < 12; i++) {
        in[i] = (int16_t)i;
    }
    CHECK(giii_aring_write(&r, in, 5) == 5);
    int16_t out[12];
    CHECK(giii_aring_read(&r, out, 3) == 3 && out[2] == 2);
    CHECK(giii_aring_write(&r, in + 5, 7) == 6); /* wraps; one sample does not fit */
    CHECK(r.overruns == 1);
    CHECK(giii_aring_avail(&r) == 8 && giii_aring_space(&r) == 0);
    CHECK(giii_aring_read(&r, out, 12) == 8);
    CHECK(out[0] == 3 && out[7] == 10);
    CHECK(giii_aring_read(&r, out, 1) == 0);
}

/* --- mixer ------------------------------------------------------------------- */

static void test_sample_plays_exactly(void)
{
    mixer(1, 40);
    static int16_t pcm[100];
    for (int i = 0; i < 100; i++) {
        pcm[i] = (int16_t)(i * 300 - 15000);
    }
    giii_voice_id_t id;
    CHECK(giii_mix_sample(&s_m, OWNER_A, GIII_AUDIO_GAME, pcm, 100, RATE, 1, false, &id) ==
          GIII_OK);
    giii_mix_render(&s_m, s_out, 120);
    for (int i = 0; i < 100; i++) {
        CHECK(abs(s_out[i] - pcm[i]) <= 3);
    }
    for (int i = 100; i < 120; i++) {
        CHECK(s_out[i] == 0);
    }
    CHECK(!giii_mix_active(&s_m, id));
    CHECK(s_m.used_budget == 0);
    /* stale id: slot is reused under a new generation */
    giii_voice_id_t id2;
    CHECK(giii_mix_sample(&s_m, OWNER_A, GIII_AUDIO_GAME, pcm, 100, RATE, 1, true, &id2) ==
          GIII_OK);
    CHECK(id2 != id && giii_mix_gain(&s_m, id, 0, 0) == GIII_ERR_STALE_HANDLE);
    giii_mix_render(&s_m, s_out, 250); /* loops */
    CHECK(abs(s_out[230] - pcm[30]) <= 3);
    CHECK(giii_mix_active(&s_m, id2));
}

static void test_resampling_and_stereo(void)
{
    mixer(2, 40);
    static int16_t pcm[2 * 50];
    for (int i = 0; i < 50; i++) {
        pcm[i * 2] = (int16_t)(i * 400);
        pcm[i * 2 + 1] = (int16_t)(-i * 400);
    }
    giii_voice_id_t id;
    CHECK(giii_mix_sample(&s_m, OWNER_A, GIII_AUDIO_MUSIC, pcm, 50, RATE / 2, 2, false, &id) ==
          GIII_OK);
    CHECK(s_m.used_budget == GIII_MIX_COST_SAMPLE + GIII_MIX_COST_RESAMPLE);
    giii_mix_render(&s_m, s_out, 110);
    /* 24 kHz -> 48 kHz: twice the frames, midpoints interpolated, channels kept apart */
    CHECK(abs(s_out[2 * 10] - 5 * 400) <= 4);
    CHECK(abs(s_out[2 * 11] - (5 * 400 + 200)) <= 4);
    CHECK(abs(s_out[2 * 11 + 1] + (5 * 400 + 200)) <= 4);
    int last = -1;
    for (int i = 0; i < 110; i++) {
        if (s_out[i * 2] != 0) {
            last = i;
        }
    }
    CHECK(last >= 98 && last <= 100);
    /* pan hard left silences the right channel */
    CHECK(giii_mix_sample(&s_m, OWNER_A, GIII_AUDIO_MUSIC, pcm, 50, RATE, 2, true, &id) == GIII_OK);
    giii_mix_pan(&s_m, id, -32767);
    giii_mix_render(&s_m, s_out, 40);
    CHECK(absmax(s_out + 1, 1) == 0 && s_out[2 * 20 + 1] == 0 && s_out[2 * 20] != 0);
}

static int crossings(const int16_t *s, uint32_t n)
{
    int c = 0;
    for (uint32_t i = 1; i < n; i++) {
        if ((s[i - 1] < 0) != (s[i] < 0)) {
            c++;
        }
    }
    return c;
}

static void test_synth_waves_and_envelope(void)
{
    const giii_adsr_t flat = {0, 0, 0, 32767};
    const uint8_t waves[] = {GIII_WAVE_SQUARE, GIII_WAVE_SAW, GIII_WAVE_TRIANGLE, GIII_WAVE_SINE};
    for (size_t w = 0; w < sizeof(waves); w++) {
        mixer(1, 40);
        giii_voice_id_t id;
        CHECK(giii_mix_synth(&s_m, OWNER_A, GIII_AUDIO_GAME, waves[w], 440000, &flat, &id) ==
              GIII_OK);
        giii_mix_render(&s_m, s_out, RATE);
        int c = crossings(s_out, RATE);
        if (c < 870 || c > 890) {
            fprintf(stderr, "wave %u: %d crossings\n", waves[w], c);
        }
        CHECK(c >= 870 && c <= 890); /* 440 Hz = 880 sign changes per second */
        CHECK(absmax(s_out, RATE) > 30000);
    }
    mixer(1, 40);
    giii_voice_id_t n;
    CHECK(giii_mix_synth(&s_m, OWNER_A, GIII_AUDIO_GAME, GIII_WAVE_NOISE, 8000000, &flat, &n) ==
          GIII_OK);
    giii_mix_render(&s_m, s_out, 4800);
    CHECK(crossings(s_out, 4800) > 200);
    CHECK(giii_mix_synth(&s_m, OWNER_A, 0, GIII_WAVE_SINE, RATE * 500u, &flat, &n) ==
          GIII_ERR_INVALID_ARG); /* at Nyquist */

    /* ADSR: 10 ms attack, 10 ms decay to half, 20 ms release */
    mixer(1, 40);
    const giii_adsr_t env = {10, 10, 20, 16384};
    giii_voice_id_t id;
    CHECK(giii_mix_synth(&s_m, OWNER_A, 0, GIII_WAVE_SQUARE, 1000000, &env, &id) == GIII_OK);
    giii_mix_render(&s_m, s_out, 240); /* 5 ms: half way up */
    CHECK(absmax(s_out + 200, 40) > 12000 && absmax(s_out + 200, 40) < 20000);
    giii_mix_render(&s_m, s_out, 2400); /* 50 ms in total: sustain */
    CHECK(abs(absmax(s_out + 2000, 400) - 16384) < 600);
    CHECK(giii_mix_note_off(&s_m, id) == GIII_OK);
    giii_mix_render(&s_m, s_out, 960 + 48);
    CHECK(!giii_mix_active(&s_m, id));
    CHECK(absmax(s_out + 960, 48) == 0);
    /* zero sustain: a pluck ends by itself */
    const giii_adsr_t pluck = {0, 5, 0, 0};
    CHECK(giii_mix_synth(&s_m, OWNER_A, 0, GIII_WAVE_SAW, 220000, &pluck, &id) == GIII_OK);
    giii_mix_render(&s_m, s_out, 480);
    CHECK(!giii_mix_active(&s_m, id));
}

static void test_fade_stop_mute_and_owner(void)
{
    mixer(1, 40);
    const giii_adsr_t flat = {0, 0, 0, 32767};
    giii_voice_id_t id, other;
    giii_mix_synth(&s_m, OWNER_A, 0, GIII_WAVE_SQUARE, 1000000, &flat, &id);
    giii_mix_synth(&s_m, OWNER_B, 0, GIII_WAVE_SQUARE, 1000000, &flat, &other);
    giii_mix_mute(&s_m, other, true);
    CHECK(giii_mix_stop(&s_m, id, 10) == GIII_OK);
    giii_mix_render(&s_m, s_out, 480 + 10);
    CHECK(absmax(s_out, 48) > absmax(s_out + 400, 48));
    CHECK(!giii_mix_active(&s_m, id));
    CHECK(giii_mix_active(&s_m, other) && absmax(s_out, 480) <= 32767);
    CHECK(giii_mix_gain(&s_m, other, 40000, 0) == GIII_ERR_INVALID_ARG);
    giii_mix_synth(&s_m, OWNER_B, 0, GIII_WAVE_SAW, 300000, &flat, &id);
    CHECK(giii_mix_voices_of(&s_m, OWNER_B) == 2);
    CHECK(giii_mix_stop_owner(&s_m, OWNER_B) == 2);
    CHECK(s_m.used_budget == 0);
}

static void test_ducking_limit_and_saturation(void)
{
    mixer(1, 40);
    const giii_adsr_t flat = {0, 0, 0, 32767};
    giii_voice_id_t game, alarm, nav;
    giii_mix_synth(&s_m, OWNER_A, GIII_AUDIO_GAME, GIII_WAVE_SQUARE, 1000000, &flat, &game);
    giii_mix_synth(&s_m, OWNER_A, GIII_AUDIO_ALARM, GIII_WAVE_SQUARE, 1000000, &flat, &alarm);
    giii_mix_synth(&s_m, OWNER_B, GIII_AUDIO_VOICE, GIII_WAVE_SQUARE, 1000000, &flat, &nav);
    giii_mix_mute(&s_m, alarm, true);
    giii_mix_mute(&s_m, nav, true);
    giii_mix_focus(&s_m, OWNER_B, GIII_Q15_ONE / 4);
    giii_mix_render(&s_m, s_out, GIII_MIX_BLOCK * 20); /* ramp in steps per block */
    CHECK(abs(absmax(s_out + GIII_MIX_BLOCK * 19, GIII_MIX_BLOCK) - 8192) < 100);
    giii_mix_mute(&s_m, game, true);
    giii_mix_mute(&s_m, alarm, false);
    giii_mix_render(&s_m, s_out, 480);
    CHECK(absmax(s_out, 480) > 32000); /* alarms are never ducked */
    giii_mix_focus(&s_m, OWNER_B, 0);
    giii_mix_mute(&s_m, alarm, true);
    giii_mix_mute(&s_m, game, false);
    giii_mix_render(&s_m, s_out, GIII_MIX_BLOCK * 20);
    CHECK(absmax(s_out + GIII_MIX_BLOCK * 19, GIII_MIX_BLOCK) == 0); /* exclusive */
    giii_mix_focus(&s_m, GIII_OWNER_NONE, 0);
    giii_mix_render(&s_m, s_out, GIII_MIX_BLOCK * 20);
    CHECK(absmax(s_out + GIII_MIX_BLOCK * 19, GIII_MIX_BLOCK) > 32000);

    /* hard limit wins over the requested volume */
    giii_mix_limit(&s_m, GIII_Q15_ONE / 2);
    giii_mix_master(&s_m, GIII_Q15_ONE);
    giii_mix_render(&s_m, s_out, 480);
    CHECK(abs(absmax(s_out, 480) - 16383) < 50);

    /* many loud voices saturate instead of wrapping around */
    mixer(1, 60);
    for (int i = 0; i < 8; i++) {
        giii_voice_id_t v;
        CHECK(giii_mix_synth(&s_m, OWNER_A, 0, GIII_WAVE_SQUARE, 1000000, &flat, &v) == GIII_OK);
    }
    giii_mix_render(&s_m, s_out, 480);
    CHECK(s_m.clipped > 0);
    CHECK(s_out[0] == 32767 && s_out[30] == -32767); /* sign kept */
}

static void test_output_ramp_against_pops(void)
{
    CHECK(giii_mix_init(&s_m, RATE, 1, 16, 40) == GIII_OK);
    const giii_adsr_t flat = {0, 0, 0, 32767};
    giii_voice_id_t id;
    giii_mix_synth(&s_m, OWNER_A, 0, GIII_WAVE_SQUARE, 100, &flat, &id); /* 0.1 Hz: DC-like */
    CHECK(giii_mix_output_idle(&s_m));
    giii_mix_output(&s_m, true, 10);
    giii_mix_render(&s_m, s_out, 960);
    CHECK(s_out[0] < 200);
    CHECK(abs(s_out[240] - 16384) < 400);
    CHECK(s_out[600] > 32000);
    for (int i = 1; i < 480; i++) {
        CHECK(s_out[i] >= s_out[i - 1]); /* no step anywhere in the ramp */
    }
    giii_mix_output(&s_m, false, 10);
    CHECK(!giii_mix_output_idle(&s_m));
    giii_mix_render(&s_m, s_out, 480);
    CHECK(s_out[479] < 200);
    giii_mix_render(&s_m, s_out, 10);
    CHECK(giii_mix_output_idle(&s_m) && s_out[9] == 0);
}

static void test_budget_and_streams(void)
{
    mixer(1, 10);
    const giii_adsr_t flat = {0, 0, 0, 32767};
    CHECK(giii_mix_capacity(&s_m, GIII_VOICE_SYNTH, RATE) == 5);
    CHECK(giii_mix_capacity(&s_m, GIII_VOICE_STREAM, 44100) == 3);
    giii_voice_id_t id;
    for (int i = 0; i < 5; i++) {
        CHECK(giii_mix_synth(&s_m, OWNER_A, 0, GIII_WAVE_SINE, 440000, &flat, &id) == GIII_OK);
    }
    CHECK(giii_mix_synth(&s_m, OWNER_A, 0, GIII_WAVE_SINE, 440000, &flat, &id) == GIII_ERR_QUOTA);
    giii_mix_stop_owner(&s_m, OWNER_A);

    static int16_t rbuf[1024];
    giii_aring_t ring;
    giii_aring_init(&ring, rbuf, 1024);
    CHECK(giii_mix_stream(&s_m, OWNER_A, GIII_AUDIO_VOICE, RATE, 1, &ring, &id) == GIII_OK);
    int16_t chunk[100];
    for (int i = 0; i < 100; i++) {
        chunk[i] = 1000;
    }
    giii_aring_write(&ring, chunk, 100);
    giii_mix_render(&s_m, s_out, 150);
    const giii_voice_t *v = giii_mix_voice(&s_m, id);
    CHECK(v != NULL && v->underruns >= 49 && v->underruns <= 53); /* silence, not a stall */
    CHECK(abs(s_out[50] - 1000) <= 3 && s_out[120] == 0);
    giii_aring_write(&ring, chunk, 100);
    CHECK(giii_mix_stream_end(&s_m, id) == GIII_OK);
    giii_mix_render(&s_m, s_out, 200);
    CHECK(!giii_mix_active(&s_m, id)); /* drained and freed */
    CHECK(abs(s_out[90] - 1000) <= 3 && s_out[150] == 0);
}

/* --- capture ------------------------------------------------------------------- */

static void test_capture_modes_meter_and_gaps(void)
{
    giii_capture_t c;
    CHECK(giii_capture_init(&c, RATE) == GIII_OK);
    static int16_t b1[4096], b2[8192], b3[4096], b4[4096];
    giii_aring_t r1, r2, r3, r4;
    giii_aring_init(&r1, b1, 4096);
    giii_aring_init(&r2, b2, 8192);
    giii_aring_init(&r3, b3, 4096);
    giii_aring_init(&r4, b4, 16); /* far too small: overruns */
    int k1, k2, k3, k4;
    char why[96];
    CHECK(giii_capture_open(&c, OWNER_A, GIII_CAPTURE_MIC1, RATE, &r1, &k1, why, sizeof(why)) ==
          GIII_OK);
    CHECK(giii_capture_open(&c, OWNER_A, GIII_CAPTURE_BOTH, RATE, &r2, &k2, why, sizeof(why)) ==
          GIII_OK);
    CHECK(giii_capture_open(&c, OWNER_B, GIII_CAPTURE_MONO, 16000, &r3, &k3, why, sizeof(why)) ==
          GIII_OK);
    CHECK(giii_capture_open(&c, OWNER_B, GIII_CAPTURE_MIC2, RATE, &r4, &k4, why, sizeof(why)) ==
          GIII_OK);
    CHECK(giii_capture_open(&c, OWNER_B, GIII_CAPTURE_MIC2, 44100, &r4, NULL, why, sizeof(why)) ==
          GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "48000");
    /* mic1: 0.5 FS sine, mic2: constant -1000 */
    static int16_t frames[2 * 4800];
    for (int i = 0; i < 4800; i++) {
        frames[i * 2] = (int16_t)lrintf(16384.0f * sinf(6.2831853f * 1000.0f * (float)i / RATE));
        frames[i * 2 + 1] = -1000;
    }
    giii_capture_feed(&c, frames, 2400, 0, 1000000);
    const giii_capture_client_t *cl = giii_capture_client(&c, k1);
    CHECK(cl->frames == 2400 && cl->t0_us == 1000000);
    static int16_t got[4800];
    CHECK(giii_aring_read(&r1, got, 4800) == 2400 && got[12] == frames[24]);
    CHECK(giii_aring_read(&r2, got, 4800) == 4800 && got[1] == -1000 && got[24] == frames[24]);
    CHECK(giii_aring_read(&r3, got, 4800) == 800); /* 48k / 3 */
    CHECK(abs(got[100] - (frames[600] + frames[602] + frames[604] - 3000) / 6) <= 1);
    CHECK(giii_capture_client(&c, k4)->overrun_frames == 2400 - 16);
    giii_level_t lv = giii_capture_level(&c);
    CHECK(abs(lv.peak[0] - 16384) < 20 && abs(lv.rms[0] - 11585) < 60);
    CHECK(lv.peak[1] == 1000 && lv.rms[1] == 1000);
    CHECK(abs(giii_level_dbfs100(lv.peak[0]) + 602) < 5);
    CHECK(giii_level_dbfs100(0) == -9600);

    /* the driver lost 300 frames: every client is told, positions stay true */
    giii_capture_feed(&c, frames + 4800, 2400, 300, 1056250);
    cl = giii_capture_client(&c, k3);
    CHECK(cl->gaps == 1 && cl->lost_frames == 100);
    CHECK(giii_capture_client(&c, k1)->lost_frames == 300);
    CHECK(c.hw_lost == 300 && c.hw_frames == 2400 + 300 + 2400);
    CHECK(giii_capture_close_owner(&c, OWNER_B) == 2);
    giii_capture_close(&c, k1);
    giii_capture_close(&c, k2);
    CHECK(!giii_capture_any(&c));
}

/* --- service --------------------------------------------------------------------- */

static giii_platform_fake_t fake;
static giii_platform_t platform;
static giii_supervisor_t sup;
static giii_app_instance_t apps[4];
static giii_audio_t au;
static int out_power[2], in_power[2], indicator[2];

static giii_err_t rt_create(void *ctx, giii_app_instance_t *inst, void **state)
{
    (void)ctx;
    *state = inst;
    return GIII_OK;
}

static giii_err_t rt_deliver(void *ctx, giii_app_instance_t *inst, void *state,
                             const giii_event_t *ev)
{
    (void)ctx;
    (void)inst;
    (void)state;
    (void)ev;
    return GIII_OK;
}

static giii_err_t p_out(void *ctx, bool on)
{
    (void)ctx;
    out_power[on]++;
    return GIII_OK;
}

static giii_err_t p_in(void *ctx, bool on)
{
    (void)ctx;
    in_power[on]++;
    return GIII_OK;
}

static void p_ind(void *ctx, bool on)
{
    (void)ctx;
    indicator[on]++;
}

static const giii_runtime_t rt = {.name = "t", .create = rt_create, .deliver = rt_deliver};
static const giii_app_desc_t app_rec = {.id = "dev.t.recorder",
                                        .sdk_min = GIII_SDK_VERSION,
                                        .runtime = "t",
                                        .permissions = GIII_PERM_MICROPHONE | GIII_PERM_BACKGROUND};
static const giii_app_desc_t app_game = {
    .id = "dev.t.game", .sdk_min = GIII_SDK_VERSION, .runtime = "t"};
static giii_owner_t rec, game;

static void service_setup(void)
{
    giii_platform_fake_init(&fake, &platform);
    giii_supervisor_config_t cfg = {.platform = &platform, .max_apps = 4, .mem_pool_bytes = 1000};
    giii_sup_init(&sup, &cfg, apps);
    giii_sup_add_runtime(&sup, &rt);
    char why[64];
    giii_sup_launch(&sup, &app_rec, true, &rec, why, sizeof(why));
    giii_sup_launch(&sup, &app_game, false, &game, why, sizeof(why));
    memset(out_power, 0, sizeof(out_power));
    memset(in_power, 0, sizeof(in_power));
    memset(indicator, 0, sizeof(indicator));
    giii_audio_config_t ac = {.rate = RATE,
                              .volume_limit_q15 = 26000,
                              .output_power = p_out,
                              .input_power = p_in,
                              .mic_indicator = p_ind};
    CHECK(giii_audio_init(&au, &ac) == GIII_OK);
    CHECK(giii_audio_attach(&au, &sup) == GIII_OK);
}

static void test_service_recording_permissions(void)
{
    service_setup();
    static int16_t buf[4096];
    giii_aring_t ring;
    giii_aring_init(&ring, buf, 4096);
    char why[96];
    int s;
    CHECK(giii_audio_capture_open(&au, rec, GIII_CAPTURE_MONO, 16000, &ring, 0, &s, why,
                                  sizeof(why)) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "microphone permission");
    CHECK(giii_audio_capture_open(&au, game, GIII_CAPTURE_MONO, 16000, &ring, 0, &s, why,
                                  sizeof(why)) == GIII_ERR_DENIED);
    giii_sup_grant(&sup, rec, GIII_PERM_MICROPHONE);
    CHECK(giii_audio_capture_open(&au, rec, GIII_CAPTURE_MONO, 16000, &ring,
                                  GIII_CAPTURE_BACKGROUND, &s, why,
                                  sizeof(why)) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "background");
    CHECK(giii_audio_capture_open(&au, rec, GIII_CAPTURE_MONO, 16000, &ring, 0, &s, why,
                                  sizeof(why)) == GIII_OK);
    CHECK(giii_audio_mic_in_use(&au) && indicator[1] == 1 && in_power[1] == 1);
    CHECK(giii_audio_capture_close(&au, game, s) == GIII_ERR_DENIED);

    /* revoke stops the recording at once and turns the indicator and ADC off */
    giii_sup_revoke(&sup, rec, GIII_PERM_MICROPHONE);
    CHECK(!giii_audio_mic_in_use(&au) && indicator[0] == 1 && in_power[0] == 1);
    CHECK(au.stats.captures_stopped_revoke == 1);
    CHECK(giii_audio_capture_info(&au, s) == NULL);

    /* screen off stops recordings that did not ask to continue */
    giii_sup_grant(&sup, rec, GIII_PERM_MICROPHONE | GIII_PERM_BACKGROUND);
    int keep;
    CHECK(giii_audio_capture_open(&au, rec, GIII_CAPTURE_MIC1, RATE, &ring, 0, &s, why,
                                  sizeof(why)) == GIII_OK);
    static int16_t buf2[64];
    giii_aring_t ring2;
    giii_aring_init(&ring2, buf2, 64);
    CHECK(giii_audio_capture_open(&au, rec, GIII_CAPTURE_MIC2, RATE, &ring2,
                                  GIII_CAPTURE_SCREEN_OFF | GIII_CAPTURE_BACKGROUND, &keep, why,
                                  sizeof(why)) == GIII_OK);
    giii_audio_screen(&au, true);
    CHECK(giii_audio_capture_info(&au, s) == NULL && giii_audio_capture_info(&au, keep) != NULL);
    CHECK(giii_audio_mic_in_use(&au));
    CHECK(giii_audio_capture_open(&au, rec, GIII_CAPTURE_MIC1, RATE, &ring, 0, &s, why,
                                  sizeof(why)) == GIII_ERR_STATE);
    giii_audio_screen(&au, false);

    /* crash: everything the app held goes away */
    giii_sup_fault(&sup, rec, GIII_ERR_CORRUPT);
    CHECK(!giii_audio_mic_in_use(&au));
    CHECK(au.stats.captures_stopped_exit == 1);
    CHECK(indicator[0] == 2);
}

static void test_service_output_lifecycle(void)
{
    service_setup();
    const giii_adsr_t flat = {0, 0, 0, 32767};
    giii_voice_id_t id;
    giii_audio_set_foreground(&au, rec);
    CHECK(giii_audio_note(&au, game, 0, GIII_WAVE_SQUARE, 440000, &flat, &id) == GIII_ERR_DENIED);
    CHECK(giii_audio_note(&au, rec, 0, GIII_WAVE_SQUARE, 440000, &flat, &id) == GIII_OK);
    CHECK(out_power[1] == 1 && au.out_powered);
    CHECK(giii_audio_voice_stop(&au, game, id, 0) == GIII_ERR_DENIED);
    giii_audio_render(&au, s_out, 4800);
    CHECK(absmax(s_out + 2400, 2400) <= 26000); /* volume limit */
    giii_audio_volume(&au, GIII_Q15_ONE);
    giii_audio_render(&au, s_out, 480);
    CHECK(absmax(s_out, 480) <= 26000);

    /* background without permission: paused, then resumed in front */
    giii_audio_set_foreground(&au, game);
    CHECK(giii_mix_voice(&au.mix, id)->paused);
    giii_audio_set_foreground(&au, rec);
    CHECK(!giii_mix_voice(&au.mix, id)->paused);

    /* app exit reclaims its voices; the amplifier ramps down and powers off */
    giii_sup_fault(&sup, rec, GIII_ERR_CORRUPT);
    CHECK(!giii_mix_active(&au.mix, id) && au.stats.voices_reclaimed == 1);
    giii_audio_tick(&au, 1000000);
    CHECK(au.out_powered); /* ramp first */
    giii_audio_render(&au, s_out, 960);
    giii_audio_tick(&au, 1100000);
    giii_audio_tick(&au, 2000000);
    CHECK(au.out_powered);
    giii_audio_tick(&au, 3200000);
    CHECK(!au.out_powered && out_power[0] == 1);
}

static void test_formats_and_providers(void)
{
    service_setup();
    giii_audio_formats_t f;
    giii_audio_formats(&au, &f);
    CHECK(f.out_rate == RATE && f.out_channels == 1 && f.out_bits == 16 && f.mics == 2);
    CHECK(f.in_hw_rate == RATE && f.nin_rates >= 6 && f.in_rates[2] == 16000);
    CHECK(f.full_duplex && !f.full_duplex_measured);
    CHECK(!f.echo_cancel); /* not assumed */
    char why[96];
    CHECK(giii_audio_check_format(&au, 0, 22050, 2, 16, why, sizeof(why)) == GIII_OK);
    CHECK(giii_audio_check_format(&au, 0, 22050, 2, 24, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK(giii_audio_check_format(&au, 1, 44100, 1, 16, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "48000");
    CHECK(giii_audio_check_format(&au, 1, 8000, 1, 16, why, sizeof(why)) == GIII_OK);
    CHECK(giii_audio_find_provider(&au, GIII_PROV_DECODER, "pcm-wav") != NULL);
    CHECK(giii_audio_find_provider(&au, GIII_PROV_ECHO_CANCEL, NULL) == NULL);
    CHECK(giii_audio_add_provider(&au, &giii_provider_wav) == GIII_ERR_EXISTS);
    CHECK(!giii_audio_find_provider(&au, GIII_PROV_DECODER, NULL)->realtime_safe);
    static const giii_audio_provider_t aec = {.name = "aec-test", .kind = GIII_PROV_ECHO_CANCEL};
    CHECK(giii_audio_add_provider(&au, &aec) == GIII_OK);
    giii_audio_formats(&au, &f);
    CHECK(f.echo_cancel);
}

static size_t make_wav(uint8_t *b, uint16_t tag, uint16_t ch, uint32_t rate, uint16_t bits,
                       uint32_t data_bytes)
{
    memcpy(b, "RIFF", 4);
    uint32_t total = 36 + data_bytes;
    memcpy(b + 4, &total, 4);
    memcpy(b + 8, "WAVEfmt ", 8);
    uint32_t fmt = 16;
    memcpy(b + 16, &fmt, 4);
    memcpy(b + 20, &tag, 2);
    memcpy(b + 22, &ch, 2);
    memcpy(b + 24, &rate, 4);
    uint32_t brate = rate * ch * bits / 8;
    memcpy(b + 28, &brate, 4);
    uint16_t align = (uint16_t)(ch * bits / 8);
    memcpy(b + 32, &align, 2);
    memcpy(b + 34, &bits, 2);
    memcpy(b + 36, "data", 4);
    memcpy(b + 40, &data_bytes, 4);
    for (uint32_t i = 0; i < data_bytes; i++) {
        b[44 + i] = (uint8_t)i;
    }
    return 44 + data_bytes;
}

static void test_wav_vad_resample(void)
{
    static uint16_t storage[512];
    uint8_t *b = (uint8_t *)storage;
    giii_wav_t w;
    char why[96];
    size_t n = make_wav(b, 1, 2, 22050, 16, 400);
    CHECK(giii_wav_parse(b, n, &w, why, sizeof(why)) == GIII_OK);
    CHECK(w.frames == 100 && w.channels == 2 && w.rate == 22050 &&
          (const uint8_t *)w.pcm == b + 44);
    CHECK(giii_wav_parse(b, n - 10, &w, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "past the end");
    n = make_wav(b, 1, 1, 8000, 8, 100);
    CHECK(giii_wav_parse(b, n, &w, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "16-bit");
    n = make_wav(b, 0xFFFE, 2, 48000, 16, 100);
    CHECK(giii_wav_parse(b, n, &w, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    n = make_wav(b, 3, 1, 48000, 16, 100);
    CHECK(giii_wav_parse(b, n, &w, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "PCM");
    n = make_wav(b, 1, 1, 48000, 16, 100);
    memmove(b + 1, b, n);
    CHECK(giii_wav_parse(b + 1, n, &w, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "aligned");
    for (size_t cut = 0; cut < n; cut++) {
        (void)giii_wav_parse(b + 1, cut, &w, why, sizeof(why)); /* never reads past cut */
    }

    giii_vad_t v;
    giii_vad_init(&v, 500, 1600);
    int16_t quiet[160] = {0};
    int16_t loud[160];
    for (int i = 0; i < 160; i++) {
        loud[i] = (int16_t)((i & 1) ? 2000 : -2000);
    }
    CHECK(!giii_vad_feed(&v, quiet, 160));
    CHECK(giii_vad_feed(&v, loud, 160));
    for (int i = 0; i < 9; i++) {
        CHECK(giii_vad_feed(&v, quiet, 160)); /* hangover */
    }
    CHECK(!giii_vad_feed(&v, quiet, 160));

    int16_t in[100];
    int16_t out[300];
    for (int i = 0; i < 100; i++) {
        in[i] = (int16_t)(i * 100);
    }
    uint32_t got = giii_resample_linear(in, 100, 16000, 1, out, 300, 48000);
    CHECK(got >= 298 && got <= 300 && abs(out[3] - 100) <= 1 && abs(out[4] - 133) <= 1);
}

/* --- codecs -------------------------------------------------------------------------- */

static uint8_t s_log[32][2];
static int s_nlog;

static void log_write(giii_i2c_fake_dev_t *d, uint8_t reg, uint8_t value, void *ctx)
{
    (void)d;
    (void)ctx;
    if (s_nlog < 32) {
        s_log[s_nlog][0] = reg;
        s_log[s_nlog][1] = value;
        s_nlog++;
    }
}

static void test_codec_sequences(void)
{
    CHECK(giii_aw88298_rate_reg(8000) == 0x14C0);
    CHECK(giii_aw88298_rate_reg(16000) == 0x14C3);
    CHECK(giii_aw88298_rate_reg(32000) == 0x14C6);
    CHECK(giii_aw88298_rate_reg(44100) == 0x14C7);
    CHECK(giii_aw88298_rate_reg(48000) == 0x14C8);
    CHECK(giii_aw88298_rate_reg(96000) == 0x14C9);

    giii_i2c_fake_t f;
    giii_i2c_bus_t bus;
    giii_i2c_fake_init(&f, &bus);
    giii_i2c_fake_dev_t *amp = giii_i2c_fake_add(&f, GIII_AW88298_ADDR);
    giii_i2c_fake_dev_t *adc = giii_i2c_fake_add(&f, GIII_ES7210_ADDR);
    giii_i2c_dev_t da, dd;
    giii_i2c_dev_init(&da, &bus, "amp", GIII_AW88298_ADDR);
    giii_i2c_dev_init(&dd, &bus, "adc", GIII_ES7210_ADDR);
    amp->on_write = log_write;
    CHECK(giii_aw88298_enable(&da, 48000, true) == GIII_OK);
    /* 16-bit registers, high byte first: the fake's 8-bit register file sees byte pairs */
    static const uint8_t expect[][2] = {{0x61, 0x06}, {0x62, 0x73}, {0x04, 0x40}, {0x05, 0x40},
                                        {0x05, 0x00}, {0x06, 0x08}, {0x06, 0x14}, {0x07, 0xC8},
                                        {0x0C, 0x00}, {0x0D, 0x64}};
    CHECK(s_nlog == 10);
    for (int i = 0; i < 10 && i < s_nlog; i++) {
        CHECK(s_log[i][0] == expect[i][0] && s_log[i][1] == expect[i][1]);
    }
    s_nlog = 0;
    CHECK(giii_aw88298_enable(&da, 48000, false) == GIII_OK);
    CHECK(s_nlog == 2 && s_log[0][0] == 0x04 && s_log[0][1] == 0x40 && s_log[1][1] == 0x00);
    amp->on_write = NULL;
    CHECK(giii_es7210_init(&dd) == GIII_OK);
    CHECK(adc->regs[0x01] == 0x14 && adc->regs[0x11] == 0x60 && adc->regs[0x4B] == 0x00 &&
          adc->regs[0x4C] == 0xFF && adc->writes[0x00] == 2);
    CHECK(giii_es7210_gain(&dd, 2, 6) == GIII_OK && adc->regs[0x44] == 0x16);
    CHECK(giii_es7210_gain(&dd, 3, 6) == GIII_ERR_INVALID_ARG);
    CHECK(giii_es7210_gain(&dd, 1, 15) == GIII_ERR_INVALID_ARG);
    CHECK(giii_es7210_power_down(&dd) == GIII_OK && adc->regs[0x4B] == 0xFF);
    adc->nack = true;
    CHECK(giii_es7210_init(&dd) != GIII_OK); /* a missing ADC fails cleanly */
}

int main(void)
{
    RUN(test_ring);
    RUN(test_sample_plays_exactly);
    RUN(test_resampling_and_stereo);
    RUN(test_synth_waves_and_envelope);
    RUN(test_fade_stop_mute_and_owner);
    RUN(test_ducking_limit_and_saturation);
    RUN(test_output_ramp_against_pops);
    RUN(test_budget_and_streams);
    RUN(test_capture_modes_meter_and_gaps);
    RUN(test_service_recording_permissions);
    RUN(test_service_output_lifecycle);
    RUN(test_formats_and_providers);
    RUN(test_wav_vad_resample);
    RUN(test_codec_sequences);
    TEST_EXIT();
}
