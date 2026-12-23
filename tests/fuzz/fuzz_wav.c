/* libFuzzer target: WAV parsing (audio files from packages / SD), then playing the result. */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "giii/audio/service.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t *copy = malloc(size + 1); /* aligned copy: malloc is at least 2-byte aligned */
    if (copy == NULL) {
        return 0;
    }
    memcpy(copy, data, size);
    giii_wav_t w;
    char why[96];
    if (giii_wav_parse(copy, size, &w, why, sizeof(why)) == GIII_OK) {
        if ((const uint8_t *)(w.pcm + (size_t)w.frames * w.channels) > copy + size) {
            __builtin_trap(); /* parsed samples must lie inside the file */
        }
        static giii_mixer_t m;
        giii_mix_init(&m, 48000, 1, 4, 20);
        giii_voice_id_t id;
        if (giii_mix_sample(&m, 1, 0, w.pcm, w.frames, w.rate, w.channels, false, &id) == GIII_OK) {
            static int16_t out[2048];
            giii_mix_render(&m, out, 2048);
        }
    }
    free(copy);
    return 0;
}
