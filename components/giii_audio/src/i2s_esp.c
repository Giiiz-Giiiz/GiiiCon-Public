#include <string.h>

#include "driver/i2s_std.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "giii/audio/i2s.h"

#define FRAMES 256

static i2s_chan_handle_t s_tx;
static i2s_chan_handle_t s_rx;
static giii_audio_t *s_audio;
static volatile uint32_t s_lost; /* frames dropped by the RX DMA since the last block */
static giii_i2s_stats_t s_stats;

static bool IRAM_ATTR on_rx_overflow(i2s_chan_handle_t h, i2s_event_data_t *ev, void *ctx)
{
    (void)h;
    (void)ctx;
    s_lost += (uint32_t)(ev->size / (2 * sizeof(int16_t)));
    return false;
}

static void audio_task(void *arg)
{
    (void)arg;
    /* heap, not static DRAM: 3 KB that only exist while audio runs */
    int16_t *mono = heap_caps_malloc(FRAMES * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL);
    int16_t *tx = heap_caps_malloc(FRAMES * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL);
    int16_t *rx = heap_caps_malloc(FRAMES * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL);
    if (mono == NULL || tx == NULL || rx == NULL) {
        vTaskDelete(NULL);
        return;
    }
    const size_t bytes = FRAMES * 2 * sizeof(int16_t);
    const int64_t block_us = (int64_t)FRAMES * 1000000 / s_audio->mix.rate;
    for (;;) {
        int64_t t0 = esp_timer_get_time();
        giii_audio_render(s_audio, mono, FRAMES);
        int64_t dt = esp_timer_get_time() - t0;
        if (dt > s_stats.render_us_max) {
            s_stats.render_us_max = dt;
        }
        if (s_audio->mix.out_channels == 1) {
            for (int i = 0; i < FRAMES; i++) {
                tx[i * 2] = mono[i]; /* one speaker: same sample on both slots */
                tx[i * 2 + 1] = mono[i];
            }
        } else {
            memcpy(tx, mono, bytes);
        }
        size_t done = 0;
        int64_t w0 = esp_timer_get_time();
        (void)i2s_channel_write(s_tx, tx, bytes, &done, portMAX_DELAY);
        if (esp_timer_get_time() - w0 > 2 * block_us) {
            s_stats.tx_late++;
        }
        size_t got = 0;
        if (i2s_channel_read(s_rx, rx, bytes, &got, pdMS_TO_TICKS(50)) == ESP_OK && got > 0) {
            uint32_t n = (uint32_t)(got / (2 * sizeof(int16_t)));
            uint32_t lost = s_lost;
            s_lost = 0;
            s_stats.rx_lost_frames += lost;
            /* the block just read ended now: its first frame was sampled n frames ago */
            int64_t t_first = esp_timer_get_time() - (int64_t)n * 1000000 / s_audio->cap.rate;
            giii_audio_capture_feed(s_audio, rx, n, lost, t_first);
        }
        s_stats.blocks++;
    }
}

giii_err_t giii_audio_i2s_start(giii_audio_t *a, const giii_i2s_pins_t *pins, int core,
                                int priority)
{
    s_audio = a;
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    chan.dma_desc_num = 4;
    chan.dma_frame_num = FRAMES;
    chan.auto_clear = true; /* underrun plays silence, not the last buffer again */
    if (i2s_new_channel(&chan, &s_tx, &s_rx) != ESP_OK) {
        return GIII_ERR_UNAVAILABLE;
    }
    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(a->mix.rate),
        .slot_cfg =
            I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg =
            {
                .mclk = pins->mclk,
                .bclk = pins->bclk,
                .ws = pins->ws,
                .dout = pins->dout,
                .din = pins->din,
            },
    };
    if (i2s_channel_init_std_mode(s_tx, &std) != ESP_OK ||
        i2s_channel_init_std_mode(s_rx, &std) != ESP_OK) {
        return GIII_ERR_UNAVAILABLE;
    }
    i2s_event_callbacks_t cbs = {.on_recv_q_ovf = on_rx_overflow};
    (void)i2s_channel_register_event_callback(s_rx, &cbs, NULL);
    if (i2s_channel_enable(s_tx) != ESP_OK || i2s_channel_enable(s_rx) != ESP_OK) {
        return GIII_ERR_UNAVAILABLE;
    }
    if (xTaskCreatePinnedToCore(audio_task, "giii.audio", 4096, NULL, priority, NULL, core) !=
        pdPASS) {
        return GIII_ERR_NO_MEM;
    }
    return GIII_OK;
}

void giii_audio_i2s_stats(giii_i2s_stats_t *out)
{
    *out = s_stats;
}
