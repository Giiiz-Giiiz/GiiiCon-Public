#include <string.h>

#include "esp_camera.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "giii/camera/esp.h"

static const char *TAG = "giii.camera";

static QueueHandle_t s_q;
static TaskHandle_t s_task;
static volatile bool s_run;
static uint8_t s_fmt;
static uint32_t s_seq;

static framesize_t frame_size(uint16_t w, uint16_t h)
{
    if (w == 160 && h == 120) {
        return FRAMESIZE_QQVGA;
    }
    if (w == 176 && h == 144) {
        return FRAMESIZE_QCIF;
    }
    if (w == 240 && h == 176) {
        return FRAMESIZE_HQVGA;
    }
    if (w == 640 && h == 480) {
        return FRAMESIZE_VGA;
    }
    return FRAMESIZE_QVGA;
}

static void capture_task(void *arg)
{
    (void)arg;
    while (s_run) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (fb == NULL) {
            continue;
        }
        if (s_fmt == GIII_PIX_RGB565) {
            /* the driver delivers RGB565 big-endian; the canvas (#12) uses little-endian */
            for (size_t i = 0; i + 1 < fb->len; i += 2) {
                uint8_t t = fb->buf[i];
                fb->buf[i] = fb->buf[i + 1];
                fb->buf[i + 1] = t;
            }
        }
        if (xQueueSend(s_q, &fb, 0) != pdTRUE) {
            esp_camera_fb_return(fb); /* OS task is behind: drop here, keep buffers moving */
        }
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static giii_err_t be_start(void *ctx, const giii_cam_mode_t *m, uint8_t buffers)
{
    (void)ctx;
    camera_config_t cfg = {
        .pin_pwdn = -1,
        .pin_reset = -1,
        .pin_xclk = -1,     /* the module has its own clock (M5CoreS3 625d80bd) */
        .pin_sccb_sda = -1, /* reuse the HAL's I2C bus on port 0 */
        .pin_sccb_scl = -1,
        .sccb_i2c_port = 0,
        .pin_d7 = 47,
        .pin_d6 = 48,
        .pin_d5 = 16,
        .pin_d4 = 15,
        .pin_d3 = 42,
        .pin_d2 = 41,
        .pin_d1 = 40,
        .pin_d0 = 39,
        .pin_vsync = 46,
        .pin_href = 38,
        .pin_pclk = 45,
        .xclk_freq_hz = 20000000,
        .ledc_timer = LEDC_TIMER_0,
        .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = m->fmt == GIII_PIX_GRAY8    ? PIXFORMAT_GRAYSCALE
                        : m->fmt == GIII_PIX_YUV422 ? PIXFORMAT_YUV422
                                                    : PIXFORMAT_RGB565,
        .frame_size = frame_size(m->w, m->h),
        .fb_count = buffers,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .grab_mode = CAMERA_GRAB_LATEST,
    };
    if (s_q == NULL) {
        s_q = xQueueCreate(4, sizeof(camera_fb_t *));
    }
    esp_err_t e = esp_camera_init(&cfg);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "esp_camera_init: %s", esp_err_to_name(e));
        return GIII_ERR_UNAVAILABLE;
    }
    s_fmt = m->fmt;
    s_run = true;
    if (xTaskCreatePinnedToCore(capture_task, "giii.cam", 3072, NULL, 5, &s_task, 0) != pdPASS) {
        s_run = false;
        esp_camera_deinit();
        return GIII_ERR_NO_MEM;
    }
    return GIII_OK;
}

static void be_stop(void *ctx)
{
    (void)ctx;
    s_run = false;
    while (s_task != NULL) {
        vTaskDelay(1);
    }
    camera_fb_t *fb;
    while (s_q != NULL && xQueueReceive(s_q, &fb, 0) == pdTRUE) {
        esp_camera_fb_return(fb);
    }
    esp_camera_deinit();
}

static void be_release(void *ctx, void *ref)
{
    (void)ctx;
    if (ref != NULL) {
        esp_camera_fb_return(ref);
    }
}

giii_err_t giii_camera_esp_backend(giii_cam_backend_t *out)
{
    *out = (giii_cam_backend_t){.start = be_start, .stop = be_stop, .release = be_release};
    return GIII_OK;
}

void giii_camera_esp_poll(giii_camera_t *c, int64_t now_us)
{
    camera_fb_t *fb;
    while (s_q != NULL && xQueueReceive(s_q, &fb, 0) == pdTRUE) {
        giii_frame_t f = {.data = fb->buf,
                          .len = fb->len,
                          .w = (uint16_t)fb->width,
                          .h = (uint16_t)fb->height,
                          .stride = (uint16_t)(fb->width * giii_pix_bytes(s_fmt)),
                          .fmt = s_fmt,
                          .t_us = (int64_t)fb->timestamp.tv_sec * 1000000 + fb->timestamp.tv_usec,
                          .seq = s_seq++,
                          .be_ref = fb};
        giii_camera_frame_in(c, &f, now_us);
    }
    giii_camera_tick(c, now_us);
}
