/* Deterministic PC backend; runtime artifacts are shared with the device. */
#include "giii/gfx/font.h"
#include "giii/lua/runtime.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii/storage/save.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static giii_platform_fake_t fake;
static giii_supervisor_t sup;
static giii_app_instance_t apps[2];
static uint16_t pixels[320 * 240];
static giii_canvas_t screen;
static giii_fs_t fs;
static giii_saves_t saves;
static FILE *audio;
static uint8_t *microphone;
static size_t mic_len, mic_offset;
static uint8_t *camera;
static size_t camera_len;
static giii_cam_mode_t camera_mode;
static uint8_t sensor_ids[16];
static giii_sensor_sample_t samples[GIII_SENSOR_COUNT];
static bool output_failed;
static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        if (fclose(f) != 0)
            output_failed = true;
        return NULL;
    }
    long file_size = ftell(f);
    if (file_size < 0 || (unsigned long)file_size > (2u << 20) || fseek(f, 0, SEEK_SET) != 0) {
        if (fclose(f) != 0)
            output_failed = true;
        return NULL;
    }
    *len = (size_t)file_size;
    uint8_t *p = malloc(*len ? *len : 1);
    if (!p || fread(p, 1, *len, f) != *len) {
        free(p);
        p = NULL;
    }
    if (fclose(f) != 0) {
        free(p);
        p = NULL;
    }
    return p;
}
static int64_t now(void *ctx)
{
    (void)ctx;
    return fake.now_us;
}
static uint32_t declared_permissions(void *ctx, const giii_app_desc_t *desc)
{
    (void)ctx;
    /* Simulation grants only declared requests; device consent is a separate workflow. */
    return desc->permissions;
}
static void log_line(void *ctx, giii_owner_t o, int level, const char *msg, size_t len)
{
    (void)ctx;
    (void)o;
    (void)level;
    if (printf("%.*s\n", (int)len, msg) < 0)
        output_failed = true;
}
static giii_canvas_t *surface(void *ctx, giii_owner_t o)
{
    (void)ctx;
    (void)o;
    return &screen;
}
static void present(void *ctx, giii_owner_t o, giii_rect_t r)
{
    (void)ctx;
    (void)o;
    (void)r;
}
static giii_feature_status_t feature(void *ctx, giii_owner_t o, const char *name)
{
    (void)ctx;
    (void)o;
    if (!strcmp(name, "speaker") || !strcmp(name, "storage"))
        return GIII_FEATURE_SUPPORTED;
    if (!strcmp(name, "camera"))
        return camera && giii_sup_has_perm(&sup, o, GIII_PERM_CAMERA) ? GIII_FEATURE_SUPPORTED
                                                                      : GIII_FEATURE_UNAVAILABLE;
    if (!strcmp(name, "microphone"))
        return microphone && giii_sup_has_perm(&sup, o, GIII_PERM_MICROPHONE)
                   ? GIII_FEATURE_SUPPORTED
                   : GIII_FEATURE_UNAVAILABLE;
    if (!strcmp(name, "sensor"))
        return GIII_FEATURE_SUPPORTED;
    return GIII_FEATURE_UNSUPPORTED;
}
static giii_err_t pcm_open(void *ctx, giii_owner_t o, uint32_t rate, uint8_t ch, void **stream)
{
    (void)ctx;
    (void)o;
    (void)rate;
    *stream = (void *)(uintptr_t)ch;
    return GIII_OK;
}
static giii_err_t pcm_write(void *ctx, void *stream, const int16_t *pcm, uint32_t frames,
                            uint32_t *accepted)
{
    (void)ctx;
    size_t n = (size_t)frames * (uintptr_t)stream;
    if (audio && fwrite(pcm, sizeof(*pcm), n, audio) != n)
        return GIII_ERR_IO;
    *accepted = frames;
    return GIII_OK;
}
static void pcm_close(void *ctx, void *stream)
{
    (void)ctx;
    (void)stream;
}
static giii_err_t mic_open(void *ctx, giii_owner_t o, uint32_t rate, uint8_t mode, void **stream)
{
    (void)ctx;
    (void)rate;
    (void)mode;
    if (!giii_sup_has_perm(&sup, o, GIII_PERM_MICROPHONE))
        return GIII_ERR_DENIED;
    if (!microphone)
        return GIII_ERR_UNSUPPORTED;
    mic_offset = 0;
    *stream = &mic_offset;
    return GIII_OK;
}
static giii_err_t mic_read(void *ctx, void *stream, int16_t *pcm, uint32_t max, uint32_t *got)
{
    (void)ctx;
    (void)stream;
    size_t n = (mic_len - mic_offset) / 2;
    if (n > max)
        n = max;
    memcpy(pcm, microphone + mic_offset, n * 2);
    mic_offset += n * 2;
    *got = (uint32_t)n;
    return GIII_OK;
}
static void mic_close(void *ctx, void *stream)
{
    (void)ctx;
    (void)stream;
}
static giii_err_t save_read(void *ctx, giii_owner_t o, const char *slot, void *buf, size_t cap,
                            size_t *len)
{
    (void)ctx;
    (void)o;
    giii_save_info_t info = {0};
    giii_err_t e = giii_save_read(&saves, slot, buf, (uint32_t)cap, &info);
    *len = info.length;
    return e;
}
static giii_err_t save_write(void *ctx, giii_owner_t o, const char *slot, const void *buf,
                             size_t len)
{
    (void)ctx;
    (void)o;
    return giii_save_write(&saves, slot, 1, buf, (uint32_t)len);
}
static giii_err_t save_remove(void *ctx, giii_owner_t o, const char *slot)
{
    (void)ctx;
    (void)o;
    return giii_save_delete(&saves, slot);
}
static giii_err_t sensor_open(void *ctx, giii_owner_t o, uint8_t sensor, uint16_t hz, uint16_t *sub)
{
    (void)ctx;
    (void)o;
    (void)hz;
    if (!sensor || sensor >= GIII_SENSOR_COUNT)
        return GIII_ERR_INVALID_ARG;
    for (unsigned i = 1; i < 16; i++)
        if (!sensor_ids[i]) {
            sensor_ids[i] = sensor;
            *sub = (uint16_t)i;
            return GIII_OK;
        }
    return GIII_ERR_NO_MEM;
}
static giii_err_t sensor_read(void *ctx, giii_owner_t o, uint16_t sub, giii_sensor_sample_t *out)
{
    (void)ctx;
    (void)o;
    if (sub >= 16 || !sensor_ids[sub])
        return GIII_ERR_STALE_HANDLE;
    *out = samples[sensor_ids[sub]];
    return out->sensor ? GIII_OK : GIII_ERR_AGAIN;
}
static void sensor_close(void *ctx, giii_owner_t o, uint16_t sub)
{
    (void)ctx;
    (void)o;
    if (sub < 16)
        sensor_ids[sub] = 0;
}
static giii_err_t cam_open(void *ctx, giii_owner_t o, const giii_cam_mode_t *mode)
{
    (void)ctx;
    if (!giii_sup_has_perm(&sup, o, GIII_PERM_CAMERA))
        return GIII_ERR_DENIED;
    if (!camera)
        return GIII_ERR_UNSUPPORTED;
    if (mode->w != 320 || mode->h != 240 || mode->fmt != GIII_PIX_RGB565)
        return GIII_ERR_UNSUPPORTED;
    camera_mode = *mode;
    return GIII_OK;
}
static giii_err_t cam_copy(void *ctx, giii_owner_t o, uint16_t frame, const giii_img_rect_t *r,
                           uint8_t fmt, uint8_t *dst, size_t cap, size_t *len)
{
    (void)ctx;
    (void)o;
    if (!camera || frame != 1)
        return GIII_ERR_STALE_HANDLE;
    if (fmt != GIII_PIX_RGB565 || r->x + r->w > 320 || r->y + r->h > 240)
        return GIII_ERR_INVALID_ARG;
    size_t n = (size_t)r->w * r->h * 2;
    if (n > cap)
        return GIII_ERR_OVERFLOW;
    for (size_t y = 0; y < r->h; y++)
        memcpy(dst + y * r->w * 2, camera + (((size_t)r->y + y) * 320 + r->x) * 2,
               (size_t)r->w * 2);
    *len = n;
    return GIII_OK;
}
static giii_err_t cam_release(void *ctx, giii_owner_t o, uint16_t frame)
{
    (void)ctx;
    (void)o;
    return frame == 1 ? GIII_OK : GIII_ERR_STALE_HANDLE;
}
static void cam_close(void *ctx, giii_owner_t o)
{
    (void)ctx;
    (void)o;
    memset(&camera_mode, 0, sizeof(camera_mode));
}
static bool capture(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    bool ok = fprintf(f, "P6\n320 240\n255\n") >= 0;
    for (size_t i = 0; i < (size_t)320 * 240 && ok; i++) {
        uint16_t p = pixels[i];
        uint8_t rgb[] = {(uint8_t)(((p >> 11) * 255) / 31), (uint8_t)((((p >> 5) & 63) * 255) / 63),
                         (uint8_t)(((p & 31) * 255) / 31)};
        if (fwrite(rgb, 1, 3, f) != 3) {
            ok = false;
            break;
        }
    }
    return fclose(f) == 0 && ok;
}
int main(int argc, char **argv)
{
    if (argc < 3 || (strcmp(argv[1], "lua") != 0 && strcmp(argv[1], "wasm") != 0)) {
        if (fprintf(stderr,
                    "usage: giii_sim lua|wasm artifact [--frames N --step-us N --seed N "
                    "--entry main.lua --screen out.ppm --storage dir --replay events --sensors "
                    "recording --camera rgb565 --audio pcm]\n") < 0)
            return 2;
        return 2;
    }
    const char *app_id = "dev.giii.sim";
    uint32_t permissions = GIII_PERM_CAMERA | GIII_PERM_MICROPHONE;
    const char *entry = "main.lua", *shot = NULL, *storage = ".giii-sim", *replay_path = NULL,
               *sensor_path = NULL;
    uint32_t frames = 60, step = 16667, seed = 1, memory = 8u << 20;
    uint32_t fault_frame = 1000000000, profile = 0;
    for (int i = 3; i < argc; i += 2) {
        if (i + 1 >= argc)
            return 2;
        if (!strcmp(argv[i], "--app-id"))
            app_id = argv[i + 1];
        else if (!strcmp(argv[i], "--entry"))
            entry = argv[i + 1];
        else if (!strcmp(argv[i], "--screen"))
            shot = argv[i + 1];
        else if (!strcmp(argv[i], "--storage"))
            storage = argv[i + 1];
        else if (!strcmp(argv[i], "--replay"))
            replay_path = argv[i + 1];
        else if (!strcmp(argv[i], "--sensors"))
            sensor_path = argv[i + 1];
        else if (!strcmp(argv[i], "--audio")) {
            audio = fopen(argv[i + 1], "wb");
            if (!audio)
                return 2;
        } else if (!strcmp(argv[i], "--mic")) {
            microphone = read_file(argv[i + 1], &mic_len);
            if (!microphone || mic_len % 2)
                return 2;
        } else if (!strcmp(argv[i], "--camera")) {
            camera = read_file(argv[i + 1], &camera_len);
            if (!camera || camera_len != sizeof(pixels))
                return 2;
        } else {
            char *end;
            errno = 0;
            unsigned long v = strtoul(argv[i + 1], &end, 10);
            if (errno || *end || v > 1000000000ul)
                return 2;
            if (!strcmp(argv[i], "--frames")) {
                if (v > 1000000)
                    return 2;
                frames = (uint32_t)v;
            } else if (!strcmp(argv[i], "--step-us"))
                step = (uint32_t)v;
            else if (!strcmp(argv[i], "--permissions"))
                permissions = (uint32_t)v;
            else if (!strcmp(argv[i], "--memory"))
                memory = (uint32_t)v;
            else if (!strcmp(argv[i], "--fault-frame"))
                fault_frame = (uint32_t)v;
            else if (!strcmp(argv[i], "--profile"))
                profile = (uint32_t)v;
            else if (!strcmp(argv[i], "--seed"))
                seed = (uint32_t)v;
            else
                return 2;
        }
    }
    if (fprintf(stderr, "PC simulation; PC speed does not guarantee device performance. seed=%u\n",
                seed) < 0)
        return 2;
    size_t len;
    uint8_t *image = read_file(argv[2], &len);
    if (!image)
        return 2;
    giii_platform_t plat;
    giii_platform_fake_init(&fake, &plat);
    giii_supervisor_config_t cfg = {.platform = &plat,
                                    .max_apps = 2,
                                    .mem_pool_bytes = 16u << 20,
                                    .stop_deadline_us = 1000000,
                                    .events_per_round = 8,
                                    .permissions_for = declared_permissions};
    giii_sup_init(&sup, &cfg, apps);
    giii_canvas_init(&screen, pixels, 320, 240, 320);
    if (!*app_id || strlen(app_id) > 96 || strchr(app_id, '/') || strchr(app_id, '\\')) {
        free(image);
        return 2;
    }
    char save_dir[128];
    int path_len = snprintf(save_dir, sizeof(save_dir), "/save/%s", app_id);
    if (path_len < 0 || (size_t)path_len >= sizeof(save_dir)) {
        free(image);
        return 2;
    }
    giii_fs_posix_init(&fs, storage);
    if (giii_fs_mkdirs(&fs, "/") != GIII_OK ||
        giii_saves_init(&saves, &fs, save_dir, 2) != GIII_OK) {
        free(image);
        return 2;
    }
    giii_wasm_host_t host = {.feature = feature,
                             .log = log_line,
                             .surface = surface,
                             .present = present,
                             .font = giii_font_builtin(),
                             .pcm_open = pcm_open,
                             .pcm_write = pcm_write,
                             .pcm_close = pcm_close,
                             .cam_open = cam_open,
                             .cam_copy = cam_copy,
                             .cam_release = cam_release,
                             .cam_close = cam_close,
                             .save_read = save_read,
                             .save_write = save_write,
                             .save_remove = save_remove,
                             .sensor_open = sensor_open,
                             .sensor_read = sensor_read,
                             .sensor_close = sensor_close,
                             .mic_open = mic_open,
                             .mic_read = mic_read,
                             .mic_close = mic_close};
    giii_lua_host_t lh = {.app = &host,
                          .save_read = save_read,
                          .save_write = save_write,
                          .save_remove = save_remove,
                          .sensor_open = sensor_open,
                          .sensor_read = sensor_read,
                          .sensor_close = sensor_close,
                          .mic_open = mic_open,
                          .mic_read = mic_read,
                          .mic_close = mic_close};
    giii_lua_runtime_t lua;
    giii_wasm_runtime_t wasm;
    bool is_lua = !strcmp(argv[1], "lua");
    giii_err_t e = is_lua ? giii_lua_runtime_init(&lua, &sup, &lh)
                          : giii_wasm_runtime_init(&wasm, &sup, &host);
    if (e != GIII_OK) {
        free(image);
        return 1;
    }
    if (is_lua) {
        lua.now_us = now;
        lua.deterministic = true;
        lua.deterministic_seed = seed;
        giii_sup_add_runtime(&sup, &lua.runtime);
    } else {
        wasm.now_us = now;
        giii_sup_add_runtime(&sup, &wasm.runtime);
    }
    giii_app_desc_t desc = {.id = app_id,
                            .sdk_min = GIII_SDK_VERSION,
                            .runtime = argv[1],
                            .entry = entry,
                            .mem_request = memory,
                            .mem_min = memory,
                            .permissions = permissions,
                            .image = image,
                            .image_size = len};
    giii_owner_t id;
    char why[256] = {0};
    e = giii_sup_launch(&sup, &desc, true, &id, why, sizeof(why));
    if (e != GIII_OK) {
        bool reported = fprintf(stderr, "%s: %s\n", giii_err_name(e), why) >= 0;
        free(image);
        return reported ? 1 : 2;
    }
    FILE *replay = replay_path ? fopen(replay_path, "r") : NULL;
    FILE *sensors = sensor_path ? fopen(sensor_path, "r") : NULL;
    if ((replay_path && !replay) || (sensor_path && !sensors))
        return 2;
    giii_event_t next = {0};
    unsigned type = 0, handle = 0;
    bool have = false;
    if (replay) {
        int n = fscanf(replay, "%" SCNd64 " %u %" SCNd32 " %" SCNd32 " %u", &next.t_us, &type,
                       &next.a, &next.b, &handle);
        if (n != EOF && n != 5)
            return 2;
        have = n == 5;
        next.type = (uint16_t)type;
        next.handle = handle;
    }
    giii_sensor_sample_t sample = {0};
    unsigned sensor = 0;
    int64_t replay_last = -1, sensor_last = -1;
    bool have_sensor = false;
    if (sensors) {
        int n = fscanf(sensors, "%" SCNd64 " %u %f %f %f %f", &sample.t_us, &sensor, &sample.v[0],
                       &sample.v[1], &sample.v[2], &sample.v[3]);
        if (n != EOF && n != 6)
            return 2;
        have_sensor = n == 6;
        sample.sensor = (uint8_t)sensor;
        sample.flags = GIII_SF_SIMULATED;
    }
    int rc = 0;
    for (uint32_t frame = 0; frame <= frames; frame++) {
        fake.now_us = (int64_t)frame * step;
        if (frame == fault_frame) {
            giii_sup_fault(&sup, id, GIII_ERR_IO);
            rc = 1;
            break;
        }
        while (have_sensor && sample.t_us <= fake.now_us) {
            if (!sample.sensor || sensor >= GIII_SENSOR_COUNT || sample.t_us < 0 ||
                sample.t_us < sensor_last) {
                rc = 2;
                break;
            }
            sensor_last = sample.t_us;
            samples[sample.sensor] = sample;
            int n = fscanf(sensors, "%" SCNd64 " %u %f %f %f %f", &sample.t_us, &sensor,
                           &sample.v[0], &sample.v[1], &sample.v[2], &sample.v[3]);
            if (n != EOF && n != 6) {
                rc = 2;
                break;
            }
            have_sensor = n == 6;
            sample.sensor = (uint8_t)sensor;
        }
        while (have && next.t_us <= fake.now_us) {
            if (type > UINT16_MAX || next.t_us < 0 || next.t_us < replay_last) {
                rc = 2;
                break;
            }
            replay_last = next.t_us;
            fake.now_us = next.t_us;
            if (giii_sup_post(&sup, id, &next) != GIII_OK) {
                rc = 1;
                break;
            }
            giii_sup_tick(&sup);
            int n = fscanf(replay, "%" SCNd64 " %u %" SCNd32 " %" SCNd32 " %u", &next.t_us, &type,
                           &next.a, &next.b, &handle);
            if (n != EOF && n != 5) {
                rc = 2;
                break;
            }
            have = n == 5;
            next.type = (uint16_t)type;
            next.handle = handle;
        }
        if (rc)
            break;
        fake.now_us = (int64_t)frame * step;
        giii_event_t tick = {.type = GIII_EVT_TICK, .t_us = fake.now_us};
        giii_sup_post(&sup, id, &tick);
        giii_sup_tick(&sup);
        if (camera_mode.w) {
            giii_event_t ev = {.type = GIII_EVT_USER + 2, .a = 1, .t_us = fake.now_us};
            giii_sup_post(&sup, id, &ev);
            giii_sup_tick(&sup);
        }
        if (apps[id - 1].state == GIII_APP_FAILED) {
            rc = 1;
            break;
        }
        if (apps[id - 1].state == GIII_APP_STOPPED)
            break;
    }
    if (profile &&
        fprintf(stderr,
                "profile: events=%u memory_peak=%u simulated_us=%" PRId64 " (not device timings)\n",
                apps[id - 1].events_delivered, apps[id - 1].mem_peak, fake.now_us) < 0)
        rc = 2;
    if (shot && !capture(shot))
        rc = 2;
    giii_sup_stop(&sup, id, GIII_OK);
    giii_sup_tick(&sup);
    fake.now_us += 2000000;
    giii_sup_tick(&sup);
    if (is_lua && lua.last_exit.errors && fprintf(stderr, "%s\n", lua.last_exit.last_error) < 0)
        rc = 2;
    if (!is_lua && wasm.last_exit.traps && fprintf(stderr, "%s\n", wasm.last_exit.last_trap) < 0)
        rc = 2;
    if (replay && fclose(replay) != 0)
        rc = 2;
    if (sensors && fclose(sensors) != 0)
        rc = 2;
    if (audio && fclose(audio))
        rc = 2;
    free(microphone);
    free(camera);
    free(image);
    if (fflush(stdout) != 0)
        rc = 2;
    if (fflush(stderr) != 0)
        rc = 2;
    return output_failed ? 2 : rc;
}
