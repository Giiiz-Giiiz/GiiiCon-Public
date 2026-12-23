/*
 * Audio sample (#14): a small synth and a voice recorder on the audio
 * service, run on the PC. The "speaker" is a WAV file and the "microphones"
 * are generated, so the whole path (permissions, capture, ring, playback
 * stream, mixer) runs without hardware:
 *
 *   ./build/host/audio_demo synth.wav recording.wav
 *
 * The SDK calls for apps arrive with #27; this uses the service API they wrap.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "giii/audio/service.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"

#define RATE 48000

static giii_audio_t s_audio;

static int write_wav(const char *path, const int16_t *pcm, uint32_t frames, uint32_t rate)
{
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        perror(path);
        return -1;
    }
    uint32_t data = frames * 2;
    uint32_t riff = 36 + data;
    uint32_t fmt = 16;
    uint16_t pcm_tag = 1;
    uint16_t ch = 1;
    uint32_t brate = rate * 2;
    uint16_t align = 2;
    uint16_t bits = 16;
    int ok = fwrite("RIFF", 1, 4, f) == 4 && fwrite(&riff, 4, 1, f) == 1 &&
             fwrite("WAVEfmt ", 1, 8, f) == 8 && fwrite(&fmt, 4, 1, f) == 1 &&
             fwrite(&pcm_tag, 2, 1, f) == 1 && fwrite(&ch, 2, 1, f) == 1 &&
             fwrite(&rate, 4, 1, f) == 1 && fwrite(&brate, 4, 1, f) == 1 &&
             fwrite(&align, 2, 1, f) == 1 && fwrite(&bits, 2, 1, f) == 1 &&
             fwrite("data", 1, 4, f) == 4 && fwrite(&data, 4, 1, f) == 1 &&
             fwrite(pcm, 2, frames, f) == frames;
    return fclose(f) == 0 && ok ? 0 : -1;
}

/* --- app 1: synth --------------------------------------------------------------- */

static uint32_t note_mhz(int semitones_from_a4)
{
    return (uint32_t)lrint(440000.0 * pow(2.0, semitones_from_a4 / 12.0));
}

static int synth(giii_owner_t app, int16_t *out, uint32_t frames)
{
    static const int melody[] = {-9, -5, -2, 3, -2, -5, -9, -14}; /* C E G C' G E C G, */
    const giii_adsr_t env = {5, 80, 60, 12000};
    uint32_t step = RATE / 4; /* quarter notes at 60 bpm */
    uint32_t done = 0;
    giii_voice_id_t v = 0;
    for (size_t i = 0; i < sizeof(melody) / sizeof(melody[0]) && done < frames; i++) {
        if (v != 0) {
            giii_audio_note_off(&s_audio, app, v);
        }
        if (giii_audio_note(&s_audio, app, GIII_AUDIO_MUSIC, GIII_WAVE_TRIANGLE,
                            note_mhz(melody[i]), &env, &v) != GIII_OK) {
            return -1;
        }
        giii_audio_voice_gain(&s_audio, app, v, GIII_Q15_ONE / 2, 0); /* headroom for overlaps */
        uint32_t n = step < frames - done ? step : frames - done;
        giii_audio_render(&s_audio, out + done, n);
        done += n;
    }
    giii_audio_note_off(&s_audio, app, v);
    giii_audio_render(&s_audio, out + done, frames - done);
    return 0;
}

/* --- app 2: recorder ---------------------------------------------------------------- */

static int recorder(giii_owner_t app, int16_t *out, uint32_t frames, uint32_t *rec_frames)
{
    static int16_t ring_buf[1 << 15];
    giii_aring_t ring;
    giii_aring_init(&ring, ring_buf, 1 << 15);
    char why[96];
    int session;
    if (giii_audio_capture_open(&s_audio, app, GIII_CAPTURE_MONO, 16000, &ring, 0, &session, why,
                                sizeof(why)) != GIII_OK) {
        printf("recorder: refused: %s\n", why);
        return -1;
    }
    /* "microphones": a 300 Hz tone on mic 1, the same tone slightly later on mic 2 */
    static int16_t hw[2 * 960];
    int64_t t = 0;
    for (int block = 0; block < 50; block++) { /* 1 s at 48 kHz in 20 ms blocks */
        for (int i = 0; i < 960; i++) {
            double ts = (block * 960 + i) / (double)RATE;
            hw[(size_t)i * 2] = (int16_t)lrint(8000.0 * sin(2 * M_PI * 300.0 * ts));
            hw[(size_t)i * 2 + 1] = (int16_t)lrint(8000.0 * sin(2 * M_PI * 300.0 * (ts - 0.0002)));
        }
        giii_audio_capture_feed(&s_audio, hw, 960, 0, t);
        t += 20000;
    }
    giii_level_t lv = giii_capture_level(&s_audio.cap);
    printf("recorder: level mic1 %.1f dBFS, mic2 %.1f dBFS\n",
           giii_level_dbfs100(lv.rms[0]) / 100.0, giii_level_dbfs100(lv.rms[1]) / 100.0);
    const giii_capture_client_t *info = giii_audio_capture_info(&s_audio, session);
    printf("recorder: %llu frames at %u Hz, %u gaps, mic %s\n", (unsigned long long)info->frames,
           (unsigned)info->rate, (unsigned)info->gaps,
           giii_audio_mic_in_use(&s_audio) ? "in use" : "idle");
    *rec_frames = (uint32_t)info->frames;
    giii_audio_capture_close(&s_audio, app, session);
    printf("recorder: stopped, mic %s\n", giii_audio_mic_in_use(&s_audio) ? "in use" : "idle");

    /* play the recording back through a stream voice (16 kHz -> 48 kHz) */
    giii_voice_id_t v;
    if (giii_audio_open_stream(&s_audio, app, GIII_AUDIO_VOICE, 16000, 1, &ring, &v) != GIII_OK) {
        return -1;
    }
    giii_audio_stream_end(&s_audio, app, v);
    giii_audio_render(&s_audio, out, frames);
    return 0;
}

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

static void on_mic(void *ctx, bool in_use)
{
    (void)ctx;
    printf("[os] microphone indicator %s\n", in_use ? "ON" : "off");
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        (void)fprintf(stderr, "usage: %s <synth.wav> <recording.wav>\n", argv[0]);
        return 2;
    }
    static giii_platform_fake_t fake;
    static giii_platform_t plat;
    static giii_supervisor_t sup;
    static giii_app_instance_t apps[2];
    giii_platform_fake_init(&fake, &plat);
    giii_supervisor_config_t sc = {.platform = &plat, .max_apps = 2, .mem_pool_bytes = 1 << 20};
    giii_sup_init(&sup, &sc, apps);
    static const giii_runtime_t rt = {.name = "demo", .create = rt_create, .deliver = rt_deliver};
    giii_sup_add_runtime(&sup, &rt);
    static const giii_app_desc_t synth_app = {
        .id = "dev.giiicon.examples.synth", .sdk_min = GIII_SDK_VERSION, .runtime = "demo"};
    static const giii_app_desc_t rec_app = {.id = "dev.giiicon.examples.recorder",
                                            .sdk_min = GIII_SDK_VERSION,
                                            .runtime = "demo",
                                            .permissions = GIII_PERM_MICROPHONE};
    giii_owner_t a, b;
    char why[96];
    giii_sup_launch(&sup, &synth_app, true, &a, why, sizeof(why));
    giii_sup_launch(&sup, &rec_app, false, &b, why, sizeof(why));

    giii_audio_config_t cfg = {.rate = RATE, .mic_indicator = on_mic};
    giii_audio_init(&s_audio, &cfg);
    giii_audio_attach(&s_audio, &sup);

    static int16_t out[RATE * 3];
    if (synth(a, out, RATE * 3) != 0 || write_wav(argv[1], out, RATE * 3, RATE) != 0) {
        return 1;
    }
    printf("synth: wrote %s (%u voices left, %u clipped samples)\n", argv[1],
           (unsigned)giii_mix_voices_of(&s_audio.mix, a), (unsigned)s_audio.mix.clipped);

    giii_sup_bring_to_front(&sup, b);
    giii_audio_set_foreground(&s_audio, b);
    uint32_t rec_frames = 0;
    if (recorder(b, out, 0, &rec_frames) != -1) {
        puts("recorder: unexpectedly allowed without permission");
        return 1;
    }
    giii_sup_grant(&sup, b, GIII_PERM_MICROPHONE);
    memset(out, 0, sizeof(out));
    if (recorder(b, out, RATE + RATE / 10, &rec_frames) != 0 ||
        write_wav(argv[2], out, RATE + RATE / 10, RATE) != 0) {
        return 1;
    }
    printf("recorder: played back %u frames into %s\n", (unsigned)rec_frames, argv[2]);
    return 0;
}
