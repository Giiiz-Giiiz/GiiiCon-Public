/* Source-rebuilt native template PC backend. Device ELF is never loaded here.
 * Host pointers/libc have host semantics; this is not a native isolation guarantee. */
#include "giii_native.h"
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t pixels[320 * 240];
static int64_t clock_us;
static int32_t exit_code;
static bool exiting;
static int32_t pcm_channels;
static FILE *pcm_output;
static int32_t pcm_handle;

int32_t giii_abi_version(void)
{
    return (GIII_NATIVE_ABI_MAJOR << 16) | GIII_NATIVE_ABI_MINOR;
}
void giii_log(int32_t level, const char *msg, uint32_t len)
{
    (void)level;
    if (len > 256)
        len = 256;
    printf("app: %.*s\n", (int)len, msg);
}
int64_t giii_time_us(void)
{
    return clock_us;
}
int32_t giii_feature(const char *name)
{
    return strcmp(name, "display") == 0 || strcmp(name, "speaker") == 0 ? 0 : 2;
}
void giii_exit(int32_t code)
{
    exiting = true;
    exit_code = code;
}
int32_t giii_gfx_size(int32_t which)
{
    return which == 0 ? 320 : 240;
}
int32_t giii_gfx_surface(uint16_t **out, int32_t *stride)
{
    if (!out || !stride)
        return -1;
    *out = pixels;
    *stride = 320;
    return 0;
}
int32_t giii_gfx_present(int32_t x, int32_t y, int32_t w, int32_t h)
{
    return x < 0 || y < 0 || w < 0 || h < 0 || x > 320 - w || y > 240 - h ? -1 : 0;
}
int32_t giii_pcm_open(int32_t rate, int32_t channels)
{
    if (rate < 8000 || rate > 48000 || channels < 1 || channels > 2)
        return -1;
    if (pcm_channels)
        return -4;
    pcm_channels = channels;
    return ++pcm_handle;
}
int32_t giii_pcm_write(int32_t pcm, const int16_t *frames, int32_t count)
{
    if (!pcm_channels || pcm != pcm_handle)
        return -8;
    if (!frames || count < 0 || count > 4096)
        return -1;
    size_t n = (size_t)count * pcm_channels;
    if (pcm_output && fwrite(frames, sizeof(*frames), n, pcm_output) != n)
        return -14;
    return count;
}
int32_t giii_pcm_close(int32_t pcm)
{
    if (!pcm_channels || pcm != pcm_handle)
        return -8;
    pcm_channels = 0;
    return 0;
}
/* This source-runner has no sensor provider. Feature discovery reports it absent. */
int32_t giii_sensor_open(const char *kind, int32_t hz)
{
    if (!kind || hz < 1 || hz > 1000)
        return -1;
    return -9;
}
int32_t giii_sensor_read(int32_t sensor, giii_native_sample_t *out)
{
    (void)sensor;
    (void)out;
    return -8;
}
int32_t giii_sensor_close(int32_t sensor)
{
    (void)sensor;
    return -8;
}
static int write_screen(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return 2;
    int rc = fprintf(f, "P6\n320 240\n255\n") < 0 ? 2 : 0;
    for (size_t i = 0; i < 320 * 240 && !rc; i++) {
        uint16_t p = pixels[i];
        uint8_t rgb[] = {(uint8_t)((p >> 11) * 255 / 31), (uint8_t)(((p >> 5) & 63) * 255 / 63),
                         (uint8_t)((p & 31) * 255 / 31)};
        if (fwrite(rgb, 1, 3, f) != 3)
            rc = 2;
    }
    if (fclose(f))
        rc = 2;
    return rc;
}
int main(int argc, char **argv)
{
    uint32_t frames = 60, step = 16667;
    const char *screen = NULL;
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 >= argc)
            return 2;
        if (!strcmp(argv[i], "--screen"))
            screen = argv[i + 1];
        else if (!strcmp(argv[i], "--audio")) {
            pcm_output = fopen(argv[i + 1], "wb");
            if (!pcm_output)
                return 2;
        } else {
            char *end;
            errno = 0;
            unsigned long value = strtoul(argv[i + 1], &end, 10);
            if (errno || *end || value > 1000000)
                return 2;
            if (!strcmp(argv[i], "--frames"))
                frames = (uint32_t)value;
            else if (!strcmp(argv[i], "--step-us"))
                step = (uint32_t)value;
            else
                return 2;
        }
    }
    fprintf(stderr, "PC native source rebuild; PC speed does not guarantee device performance. No "
                    "Xtensa ELF execution or native isolation guarantee.\n");
    const giii_native_app_t *app = giii_native_main();
    if (!app || !app->on_event)
        return 1;
    giii_native_event_t event = {.type = GIII_NEV_START};
    int rc = app->on_event(&event) ? 1 : 0;
    event.type = GIII_NEV_FOREGROUND;
    if (!rc && app->on_event(&event))
        rc = 1;
    for (uint32_t i = 0; i < frames && !rc && !exiting; i++) {
        clock_us = (int64_t)(i + 1) * step;
        event = (giii_native_event_t){.type = GIII_NEV_TICK, .t_us = clock_us};
        if (app->on_event(&event))
            rc = 1;
    }
    event.type = GIII_NEV_STOP;
    if (app->on_event(&event))
        rc = 1;
    if (screen && write_screen(screen))
        rc = 2;
    if (pcm_output && fclose(pcm_output))
        rc = 2;
    return exit_code != 0 ? 1 : rc;
}
