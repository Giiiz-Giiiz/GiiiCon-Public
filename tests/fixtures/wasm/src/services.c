/* Additive SDK services: round-trip data, unaligned outputs and trap/cleanup checks. */
#include "giii_wasm.h"
static int32_t mic, sensor;
static uint8_t data[33];
int32_t giii_start(void)
{
    mic = giii_mic_open(16000, GIII_MIC_MONO);
    sensor = giii_sensor_open(1, 30);
    int32_t a = giii_save_write("state", 5, "hello", 5);
    int32_t b = giii_save_read("state", 5, data, 33);
    int32_t c = giii_mic_read(mic, (int16_t *)(data + 1), 4);
    int32_t d = giii_sensor_read(sensor, (giii_sensor_sample_t *)(data + 1));
    int32_t invalid = giii_save_write("../bad", 6, data, 1);
    int32_t wrong = giii_sensor_read(mic, (giii_sensor_sample_t *)data);
    giii_log(1, a == 0 && b == 5 && c == 4 && d == 0 && invalid == -1 && wrong < 0
                    ? "services ok"
                    : "services BAD");
    return 0;
}
int32_t giii_event(int32_t type, int32_t a, int32_t b, int32_t h, int64_t t)
{
    (void)b;
    (void)h;
    (void)t;
    if (type != 128)
        return 0;
    if (a == 1)
        return giii_sensor_read(sensor, (giii_sensor_sample_t *)(uintptr_t)0xFFFFFFF0u);
    if (a == 2)
        return giii_mic_read(mic, (int16_t *)(uintptr_t)0xFFFFFFF0u, 4);
    if (a == 3)
        return giii_save_read("state", 5, (void *)(uintptr_t)0xFFFFFFF0u, 32);
    if (a == 4) {
        giii_mic_close(mic);
        giii_sensor_close(sensor);
        giii_log(1, giii_mic_read(mic, (int16_t *)data, 4) < 0 &&
                            giii_sensor_read(sensor, (giii_sensor_sample_t *)data) < 0
                        ? "stale ok"
                        : "stale BAD");
        return 0;
    }
    return 1;
}
