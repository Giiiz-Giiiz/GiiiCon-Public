/*
 * Full-duplex I2S for the shared speaker / microphone bus (ESP-IDF only).
 * One controller, one clock: TX and RX are created together so neither side
 * can reconfigure the other (the problem with initialising the speaker and
 * microphone libraries separately). The audio task renders the mixer into
 * TX and feeds RX blocks to capture with timestamps and lost-frame counts.
 */
#pragma once

#include "giii/audio/service.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int mclk, bclk, ws, dout, din;
} giii_i2s_pins_t;

typedef struct {
    uint32_t blocks;
    uint32_t rx_lost_frames;
    uint32_t tx_late; /* writes that waited longer than one block */
    int64_t render_us_max;
} giii_i2s_stats_t;

giii_err_t giii_audio_i2s_start(giii_audio_t *a, const giii_i2s_pins_t *pins, int core,
                                int priority);
void giii_audio_i2s_stats(giii_i2s_stats_t *out);

#ifdef __cplusplus
}
#endif
