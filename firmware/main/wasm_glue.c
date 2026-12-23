#include "wasm_glue.h"

#include "bus_glue.h"
#include "net_glue.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "giii/gfx/font.h"
#include "giii/wasm/runtime.h"

static const char *TAG = "giii.wasm";

static wasm_glue_config_t s_cfg;
static giii_wasm_runtime_t *s_rt;
static giii_wasm_host_t s_host;

/* One full-screen app layer for the foreground WASM app. */
static struct {
    giii_owner_t owner;
    uint16_t layer;
    giii_canvas_t canvas;
    uint16_t *px;
} s_screen;

typedef struct {
    giii_aring_t ring;
    int16_t buf[4096];
    giii_voice_id_t voice;
    giii_owner_t owner;
    uint8_t channels;
} stream_t;

static giii_feature_status_t feature(void *ctx, giii_owner_t o, const char *name)
{
    (void)ctx;
    (void)o;
    giii_net_app_t *net = net_app_facade();
    if (strcmp(name, "network") == 0 || strcmp(name, "network.tls") == 0 ||
        strcmp(name, "network.https") == 0 || strcmp(name, "network.websocket") == 0) {
        return net != NULL && net->net != NULL && (strcmp(name, "network") == 0 || net->net->be.tls)
                   ? GIII_FEATURE_SUPPORTED
                   : GIII_FEATURE_UNSUPPORTED;
    }
    if (strcmp(name, "bluetooth.le") == 0 || strcmp(name, "network.peer") == 0) {
        return net != NULL && net->ble != NULL ? GIII_FEATURE_SUPPORTED : GIII_FEATURE_UNSUPPORTED;
    }
    return bus_glue_feature(s_cfg.board, name); /* devices and providers too (#26) */
}

static void app_log(void *ctx, giii_owner_t o, int level, const char *msg, size_t len)
{
    (void)ctx;
    static const char *TAG = "giii.app"; /* WASM and Lua apps share this host */
    /* goes to the console, or framed to the companion's `giii usb logs` (#20) */
    if (level >= 3) {
        ESP_LOGE(TAG, "app %u: %.*s", (unsigned)o, (int)len, msg);
    } else {
        ESP_LOGI(TAG, "app %u: %.*s", (unsigned)o, (int)len, msg);
    }
}

/* Apps that draw somewhere else than the screen: Home widgets (#25), by their launch desc. */
#define SURFACES 4
static struct {
    const giii_app_desc_t *desc;
    giii_canvas_t *canvas;
} s_surf[SURFACES];

void wasm_glue_set_surface(const giii_app_desc_t *desc, giii_canvas_t *canvas)
{
    int free_i = -1;
    for (int i = 0; i < SURFACES; i++) {
        if (s_surf[i].desc == desc) {
            s_surf[i].canvas = canvas;
            if (canvas == NULL) {
                s_surf[i].desc = NULL;
            }
            return;
        }
        if (s_surf[i].desc == NULL && free_i < 0) {
            free_i = i;
        }
    }
    if (canvas != NULL && free_i >= 0) {
        s_surf[free_i].desc = desc;
        s_surf[free_i].canvas = canvas;
    }
}

static giii_canvas_t *own_surface(giii_owner_t o)
{
    giii_app_instance_t *a = giii_sup_app(s_cfg.sup, o);
    for (int i = 0; a != NULL && i < SURFACES; i++) {
        if (s_surf[i].desc != NULL && s_surf[i].desc == a->desc) {
            return s_surf[i].canvas;
        }
    }
    return NULL;
}

static giii_canvas_t *surface(void *ctx, giii_owner_t o)
{
    (void)ctx;
    giii_canvas_t *own = own_surface(o);
    if (own != NULL) {
        return own; /* the shell shows it (Home widgets) */
    }
    if (s_cfg.comp == NULL) {
        return NULL;
    }
    if (s_screen.px == NULL) {
        s_screen.px =
            heap_caps_malloc_prefer(320 * 240 * 2, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        if (s_screen.px == NULL) {
            return NULL;
        }
        giii_canvas_init(&s_screen.canvas, s_screen.px, 320, 240, 320);
    }
    if (s_screen.owner != o) {
        if (s_screen.layer != 0) {
            (void)giii_comp_remove(s_cfg.comp, s_screen.owner, s_screen.layer);
            s_screen.layer = 0;
        }
        if (giii_comp_add(s_cfg.comp, o, GIII_LAYER_APP, &s_screen.canvas, 0, 0, 0, -1,
                          &s_screen.layer) != GIII_OK) {
            return NULL;
        }
        s_screen.owner = o;
    }
    return &s_screen.canvas;
}

static void present(void *ctx, giii_owner_t o, giii_rect_t r)
{
    (void)ctx;
    if (s_screen.owner == o && s_screen.layer != 0) {
        (void)giii_comp_damage(s_cfg.comp, o, s_screen.layer, r);
        (void)giii_comp_compose(s_cfg.comp);
    }
}

static giii_err_t pcm_open(void *ctx, giii_owner_t o, uint32_t rate, uint8_t ch, void **out)
{
    (void)ctx;
    if (s_cfg.audio == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    stream_t *s = heap_caps_malloc(sizeof(*s), MALLOC_CAP_INTERNAL); /* read by the I2S task */
    if (s == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_aring_init(&s->ring, s->buf, sizeof(s->buf) / sizeof(s->buf[0]));
    s->owner = o;
    s->channels = ch;
    giii_err_t err =
        giii_audio_open_stream(s_cfg.audio, o, GIII_AUDIO_GAME, rate, ch, &s->ring, &s->voice);
    if (err != GIII_OK) {
        heap_caps_free(s);
        return err;
    }
    *out = s;
    return GIII_OK;
}

static giii_err_t pcm_write(void *ctx, void *stream, const int16_t *pcm, uint32_t frames,
                            uint32_t *accepted)
{
    (void)ctx;
    stream_t *s = stream;
    *accepted = giii_aring_write(&s->ring, pcm, frames * s->channels) / s->channels;
    return GIII_OK;
}

static void pcm_close(void *ctx, void *stream)
{
    (void)ctx;
    stream_t *s = stream;
    (void)giii_audio_voice_stop(s_cfg.audio, s->owner, s->voice, 0); /* the mixer lets go */
    heap_caps_free(s);
}

static giii_err_t cam_open(void *ctx, giii_owner_t o, const giii_cam_mode_t *m)
{
    (void)ctx;
    char why[96];
    return s_cfg.camera != NULL ? giii_camera_open(s_cfg.camera, o, m, 2, why, sizeof(why))
                                : GIII_ERR_UNSUPPORTED;
}

static giii_err_t cam_copy(void *ctx, giii_owner_t o, uint16_t frame, const giii_img_rect_t *r,
                           uint8_t fmt, uint8_t *dst, size_t cap, size_t *len)
{
    (void)ctx;
    return giii_camera_copy(s_cfg.camera, o, frame, r, fmt, dst, cap, len);
}

static giii_err_t cam_release(void *ctx, giii_owner_t o, uint16_t frame)
{
    (void)ctx;
    return giii_camera_release(s_cfg.camera, o, frame);
}

static void cam_close(void *ctx, giii_owner_t o)
{
    (void)ctx;
    (void)giii_camera_close(s_cfg.camera, o);
}

static void app_exit(void *ctx, giii_owner_t o)
{
    (void)ctx;
    if (s_screen.owner == o && s_screen.layer != 0) {
        (void)giii_comp_remove(s_cfg.comp, o, s_screen.layer);
        (void)giii_comp_compose(s_cfg.comp);
        s_screen.layer = 0;
        s_screen.owner = GIII_OWNER_NONE;
    }
}

static int64_t clock_us(void *ctx)
{
    (void)ctx;
    return esp_timer_get_time();
}

void wasm_glue_start(const wasm_glue_config_t *cfg)
{
    s_cfg = *cfg;
    s_host = (giii_wasm_host_t){.feature = feature,
                                .log = app_log,
                                .surface = surface,
                                .present = present,
                                .font = giii_font_builtin(),
                                .pcm_open = cfg->audio != NULL ? pcm_open : NULL,
                                .pcm_write = pcm_write,
                                .pcm_close = pcm_close,
                                .cam_open = cfg->camera != NULL ? cam_open : NULL,
                                .cam_copy = cam_copy,
                                .cam_release = cam_release,
                                .cam_close = cam_close,
                                .network = net_app_facade(),
                                .app_exit = app_exit};
    s_rt = heap_caps_malloc_prefer(sizeof(*s_rt), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s_rt == NULL || giii_wasm_runtime_init(s_rt, cfg->sup, &s_host) != GIII_OK) {
        ESP_LOGE(TAG, "WASM runtime unavailable");
        return;
    }
    s_rt->now_us = clock_us;
    giii_sup_add_runtime(cfg->sup, &s_rt->runtime);
    ESP_LOGI(TAG, "WASM runtime (WAMR fast interpreter, ABI v%d)", GIII_WASM_ABI);
}

const giii_wasm_host_t *wasm_glue_host(void)
{
    return &s_host;
}

void wasm_glue_set_services(const giii_wasm_host_t *services)
{
    s_host.save_read = services->save_read;
    s_host.save_write = services->save_write;
    s_host.save_remove = services->save_remove;
    s_host.sensor_open = services->sensor_open;
    s_host.sensor_read = services->sensor_read;
    s_host.sensor_close = services->sensor_close;
    s_host.mic_open = services->mic_open;
    s_host.mic_read = services->mic_read;
    s_host.mic_close = services->mic_close;
    s_host.usb_lease = services->usb_lease;
    s_host.usb_send = services->usb_send;
    s_host.usb_mode = services->usb_mode;
    s_host.bus = services->bus;
    s_host.devices = services->devices;
}
