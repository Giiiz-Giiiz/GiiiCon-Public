#include <math.h>

#include "giii/hal/i2c.h"
#include "giii/sensor/chips.h"
#include "giii/sensor/sensor.h"
#include "giii_test.h"

#define G 9.80665f
#define NEAR(a, b, eps) (fabsf((float)(a) - (float)(b)) <= (eps))

/* --- chips on the fake bus ------------------------------------------------------------ */

static giii_i2c_fake_t s_f;
static giii_i2c_bus_t s_bus;
static uint8_t s_init_bytes[64];
static uint32_t s_init_count;

static void bmi_write(giii_i2c_fake_dev_t *d, uint8_t reg, uint8_t v, void *ctx)
{
    (void)ctx;
    if (reg >= 0x5E && reg < 0x5E + 32 && d->writes[0x59] == 1) {
        if (s_init_count < sizeof(s_init_bytes)) {
            s_init_bytes[s_init_count] = v;
        }
        s_init_count++; /* bytes of the microcode burst (INIT_DATA does not auto-increment) */
    }
    if (reg == 0x59 && v == 0x01) {
        d->regs[0x21] = 0x01; /* INTERNAL_STATUS: init ok */
    }
}

static void test_bmi270(void)
{
    giii_i2c_fake_init(&s_f, &s_bus);
    giii_i2c_fake_dev_t *chip = giii_i2c_fake_add(&s_f, GIII_BMI270_ADDR);
    giii_i2c_dev_t dev;
    giii_i2c_dev_init(&dev, &s_bus, "imu", GIII_BMI270_ADDR);
    giii_bmi270_t b;
    CHECK(giii_bmi270_init(&b, &dev, NULL) == GIII_ERR_UNAVAILABLE); /* wrong id */
    chip->regs[0x00] = GIII_BMI270_CHIP_ID;
    giii_i2c_dev_init(&dev, &s_bus, "imu", GIII_BMI270_ADDR); /* the probe marked it wrong-id */
    CHECK(giii_bmi270_init(&b, &dev, NULL) == GIII_ERR_IO);   /* microcode not accepted */
    chip->on_write = bmi_write;
    memset(chip->writes, 0, sizeof(chip->writes));
    s_init_count = 0;
    CHECK(giii_bmi270_init(&b, &dev, NULL) == GIII_OK);
    CHECK(s_init_count >= 8192);
    CHECK(memcmp(s_init_bytes, giii_bmi270_config, 32) == 0);
    CHECK(chip->regs[0x41] == 0x01 && chip->regs[0x43] == 0x00 && chip->regs[0x7D] == 0x00);
    uint16_t hz;
    CHECK(giii_bmi270_accel(&b, 100, &hz) == GIII_OK && hz == 100 && chip->regs[0x40] == 0xA8);
    CHECK(chip->regs[0x7D] == 0x04);
    CHECK(giii_bmi270_accel(&b, 60, &hz) == GIII_OK && hz == 100);
    CHECK(giii_bmi270_accel(&b, 3000, &hz) == GIII_OK && hz == 1600);
    CHECK(giii_bmi270_gyro(&b, 10, &hz) == GIII_OK && hz == 25 && chip->regs[0x7D] == 0x06);
    CHECK(giii_bmi270_accel(&b, 0, &hz) == GIII_OK && hz == 0 && chip->regs[0x7D] == 0x02);
    /* data: +1 g on z at +-4 g, -500 dps on x */
    const uint8_t data[15] = {0, 0, 0, 0, 0x00, 0x20, 0x00, 0xC0, 0, 0, 0, 0, 0x10, 0x00, 0x00};
    memcpy(&chip->regs[0x0C], data, sizeof(data));
    int16_t acc[3], gyr[3];
    uint32_t st;
    CHECK(giii_bmi270_read(&b, acc, gyr, &st) == GIII_OK);
    CHECK(acc[2] == 8192 && NEAR(giii_bmi270_acc_ms2(&b, acc[2]), G, 0.001f));
    CHECK(gyr[0] == -16384 && NEAR(giii_bmi270_gyr_rads(&b, gyr[0]), -1000.0f * 0.0174533f, 0.01f));
    CHECK(st == 0x10);
    CHECK(giii_bmi270_aux_write(&b, 0x4B, 1) == GIII_ERR_STATE); /* aux not enabled */
    CHECK(giii_bmi270_aux_enable(&b, GIII_BMM150_ADDR) == GIII_OK);
    CHECK(chip->regs[0x4B] == 0x20 && chip->regs[0x4C] == 0x83 && chip->regs[0x6B] == 0x20);
    CHECK(giii_bmi270_aux_write(&b, 0x4C, 0x06) == GIII_OK);
    CHECK(chip->regs[0x4F] == 0x06 && chip->regs[0x4E] == 0x4C);
    chip->regs[0x04] = 0x32;
    uint8_t id;
    CHECK(giii_bmi270_aux_read(&b, 0x40, &id, 1) == GIII_OK && id == 0x32 &&
          chip->regs[0x4D] == 0x40);
    giii_bmm150_t mag;
    CHECK(giii_bmm150_init(&mag, &b) == GIII_OK); /* id via aux data register */
    float ut[3];
    CHECK(giii_bmm150_read(&mag, ut) == GIII_ERR_AGAIN); /* untrimmed fake part */
    chip->regs[0x04] = 0x00;
    CHECK(giii_bmm150_init(&mag, &b) == GIII_ERR_UNAVAILABLE);
}

static void test_bmm150_compensation(void)
{
    /* trim values in the range real parts report */
    giii_bmm150_trim_t t = {.x1 = 0,
                            .y1 = 0,
                            .x2 = 26,
                            .y2 = 26,
                            .xy2 = -3,
                            .xy1 = 29,
                            .z1 = 24747,
                            .z2 = 763,
                            .z3 = 0,
                            .z4 = 0,
                            .xyz1 = 6615};
    float a[3], b[3];
    CHECK(giii_bmm150_compensate(&t, 1000, 1000, 1000, 6000, a));
    CHECK(giii_bmm150_compensate(&t, 2000, -1000, 2000, 6000, b));
    CHECK(b[0] > a[0] && b[1] < 0 && b[2] > a[2]);
    CHECK(NEAR(a[0], a[1], 0.01f));                           /* same trims, same raw: same field */
    CHECK(!giii_bmm150_compensate(&t, -4096, 0, 0, 6000, a)); /* overflow marker */
    CHECK(!giii_bmm150_compensate(&t, 0, 0, -16384, 6000, a));
    CHECK(!giii_bmm150_compensate(&t, 0, 0, 0, 0, a));
    t.xyz1 = 0;
    CHECK(!giii_bmm150_compensate(&t, 10, 10, 10, 6000, a));
}

static void test_ltr553(void)
{
    giii_i2c_fake_init(&s_f, &s_bus);
    giii_i2c_fake_dev_t *chip = giii_i2c_fake_add(&s_f, GIII_LTR553_ADDR);
    giii_i2c_dev_t dev;
    giii_i2c_dev_init(&dev, &s_bus, "als", GIII_LTR553_ADDR);
    CHECK(giii_ltr553_init(&dev) == GIII_ERR_UNAVAILABLE);
    chip->regs[0x86] = 0x92;
    giii_i2c_dev_init(&dev, &s_bus, "als", GIII_LTR553_ADDR);
    CHECK(giii_ltr553_init(&dev) == GIII_OK && chip->regs[0x85] == 0x03 && chip->regs[0x80] == 0);
    CHECK(giii_ltr553_power(&dev, true, true) == GIII_OK && chip->regs[0x80] == 0x01 &&
          chip->regs[0x81] == 0x03);
    CHECK(NEAR(giii_ltr553_lux_from(100, 20), 199.55f, 0.05f));
    CHECK(giii_ltr553_lux_from(0, 0) == 0.0f);
    CHECK(giii_ltr553_lux_from(10, 100) == 0.0f); /* ratio above 0.85: IR only */
    const uint8_t als[4] = {20, 0, 100, 0};       /* CH1, CH0 */
    memcpy(&chip->regs[0x88], als, 4);
    float lux;
    CHECK(giii_ltr553_lux(&dev, &lux) == GIII_OK && NEAR(lux, 199.55f, 0.05f));
    chip->regs[0x8D] = 0xFF;
    chip->regs[0x8E] = 0x87;
    uint16_t ps;
    bool sat;
    CHECK(giii_ltr553_ps(&dev, &ps, &sat) == GIII_OK && ps == 2047 && sat);
}

/* --- service ---------------------------------------------------------------------------- */

static int s_rate_calls;
static uint16_t s_rate[GIII_SENSOR_COUNT];
static bool s_hw_fail;

static giii_err_t hw_rate(void *ctx, uint8_t sensor, uint16_t hz, uint16_t *actual)
{
    (void)ctx;
    s_rate_calls++;
    if (s_hw_fail && hz > 0) {
        return GIII_ERR_TIMEOUT;
    }
    static const uint16_t steps[] = {2, 10, 12, 25, 50, 100, 200};
    uint16_t a = 0;
    for (size_t i = 0; hz > 0 && i < sizeof(steps) / sizeof(steps[0]); i++) {
        a = steps[i];
        if (steps[i] >= hz) {
            break;
        }
    }
    s_rate[sensor] = a;
    *actual = a;
    return GIII_OK;
}

typedef struct {
    giii_owner_t owner;
    uint16_t sub;
    giii_sensor_sample_t s;
} srec_t;

static srec_t s_recs[4096];
static int s_nrec;
static int s_events[8];
static int32_t s_last_event_value;
static int s_bright_calls;
static uint8_t s_bright;

static void on_sample(void *ctx, giii_owner_t owner, uint16_t sub, const giii_sensor_sample_t *s)
{
    (void)ctx;
    if (s_nrec < 4096) {
        s_recs[s_nrec++] = (srec_t){owner, sub, *s};
    }
}

static void on_event(void *ctx, giii_owner_t owner, uint16_t sub, uint8_t ev, int32_t value)
{
    (void)ctx;
    (void)owner;
    (void)sub;
    if (ev < 8) {
        s_events[ev]++;
    }
    s_last_event_value = value;
}

static void on_bright(void *ctx, uint8_t level)
{
    (void)ctx;
    s_bright_calls++;
    s_bright = level;
}

static giii_sensors_t s_s;

static void svc_setup(void)
{
    memset(s_rate, 0, sizeof(s_rate));
    s_rate_calls = 0;
    s_hw_fail = false;
    s_nrec = 0;
    memset(s_events, 0, sizeof(s_events));
    s_bright_calls = 0;
    giii_sensors_config_t cfg = {.hw = {.rate = hw_rate, .max_hz = {0, 200, 200, 25, 10, 10, 0}},
                                 .deliver = on_sample,
                                 .deliver_event = on_event,
                                 .on_brightness = on_bright};
    CHECK(giii_sensors_init(&s_s, &cfg) == GIII_OK);
}

static int count_sub(uint16_t sub)
{
    int n = 0;
    for (int i = 0; i < s_nrec; i++) {
        n += s_recs[i].sub == sub;
    }
    return n;
}

static void push_n(uint8_t sensor, int n, int64_t *t, int64_t period, const float v[4])
{
    for (int i = 0; i < n; i++) {
        giii_sensors_push(&s_s, sensor, *t, v, 0);
        *t += period;
    }
}

static void test_rates_are_shared(void)
{
    svc_setup();
    uint16_t a, b;
    char why[64];
    CHECK(giii_sensors_subscribe(&s_s, 1, GIII_SENSOR_ORIENTATION + 1, 10, 0, &a, why,
                                 sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK(giii_sensors_subscribe(&s_s, 1, GIII_SENSOR_ACCEL, 30, 0, &a, why, sizeof(why)) ==
          GIII_OK);
    CHECK(s_rate[GIII_SENSOR_ACCEL] == 50 && giii_sensors_actual_hz(&s_s, a) == 30);
    CHECK(giii_sensors_subscribe(&s_s, 2, GIII_SENSOR_ACCEL, 100, 0, &b, why, sizeof(why)) ==
          GIII_OK);
    CHECK(s_rate[GIII_SENSOR_ACCEL] == 100);
    int calls = s_rate_calls;
    uint16_t c;
    CHECK(giii_sensors_subscribe(&s_s, 3, GIII_SENSOR_ACCEL, 100, 0, &c, why, sizeof(why)) ==
          GIII_OK);
    CHECK(s_rate_calls == calls); /* no re-initialisation for a third reader */
    giii_sensors_unsubscribe(&s_s, 3, c);
    float g[4] = {0, 0, G, 0};
    int64_t t = 1000000;
    push_n(GIII_SENSOR_ACCEL, 100, &t, 10000, g); /* 1 s at 100 Hz */
    CHECK(count_sub(b) == 100);
    CHECK(count_sub(a) >= 29 && count_sub(a) <= 34); /* decimated to ~30 Hz */
    /* a gap: the sensor delivered nothing for 50 ms */
    t += 50000;
    push_n(GIII_SENSOR_ACCEL, 1, &t, 10000, g);
    CHECK(s_recs[s_nrec - 1].s.missed == 5 && s_s.st[GIII_SENSOR_ACCEL].missed == 5);
    CHECK(giii_sensors_unsubscribe(&s_s, 1, b) == GIII_ERR_STALE_HANDLE); /* not 1's */
    giii_sensors_unsubscribe(&s_s, 2, b);
    CHECK(s_rate[GIII_SENSOR_ACCEL] == 50);
    giii_sensors_owner_exit(&s_s, 1);
    CHECK(s_rate[GIII_SENSOR_ACCEL] == 0 && !s_s.st[GIII_SENSOR_ACCEL].running);
    int n = s_nrec;
    push_n(GIII_SENSOR_ACCEL, 3, &t, 10000, g);
    CHECK(s_nrec == n); /* stopped sensors deliver nothing */
}

static void test_values_quality_frames(void)
{
    svc_setup();
    uint16_t acc, raw, scr, mag;
    char why[64];
    giii_axis_map_t m = {{1, 0, 2}, {1, -1, 1}}; /* chip y -> device x, chip x -> -device y */
    giii_sensors_axis_map(&s_s, GIII_SENSOR_ACCEL, &m);
    giii_sensors_subscribe(&s_s, 1, GIII_SENSOR_ACCEL, 100, 0, &acc, why, sizeof(why));
    giii_sensors_subscribe(&s_s, 1, GIII_SENSOR_ACCEL, 100, GIII_SUB_RAW, &raw, why, sizeof(why));
    giii_sensors_subscribe(&s_s, 1, GIII_SENSOR_ACCEL, 100, GIII_SUB_SCREEN_FRAME, &scr, why,
                           sizeof(why));
    giii_calib_t cal = {.magic = 0x4C414347u,
                        .version = 1,
                        .sensor = GIII_SENSOR_ACCEL,
                        .offset = {0.5f, 0, 0},
                        .scale = {1, 1, 1}};
    CHECK(giii_sensors_calibrate(&s_s, &cal) == GIII_OK);
    cal.scale[1] = 5.0f;
    CHECK(giii_sensors_calibrate(&s_s, &cal) == GIII_ERR_INVALID_ARG);
    giii_sensors_rotation(&s_s, 1);
    float v[4] = {1.0f, 2.0f, 3.0f, 0};
    giii_sensors_push(&s_s, GIII_SENSOR_ACCEL, 1000, v, 0);
    CHECK(s_nrec == 3);
    const giii_sensor_sample_t *c = &s_recs[0].s;
    CHECK(NEAR(c->v[0], 2.0f - 0.5f, 1e-5f) && NEAR(c->v[1], -1.0f, 1e-5f) && c->v[2] == 3.0f);
    CHECK(!(c->flags & GIII_SF_RAW));
    CHECK(NEAR(s_recs[1].s.v[0], 2.0f, 1e-5f) && (s_recs[1].s.flags & GIII_SF_RAW));
    CHECK(NEAR(s_recs[2].s.v[0], -1.0f, 1e-5f) && NEAR(s_recs[2].s.v[1], -1.5f, 1e-5f) &&
          (s_recs[2].s.flags & GIII_SF_SCREEN));
    /* abnormal values never reach apps */
    float spike[4] = {500.0f, 0, 0, 0};
    float nan[4] = {NAN, 0, 0, 0};
    giii_sensors_push(&s_s, GIII_SENSOR_ACCEL, 2000, spike, 0);
    giii_sensors_push(&s_s, GIII_SENSOR_ACCEL, 3000, nan, 0);
    CHECK(s_nrec == 3 && s_s.st[GIII_SENSOR_ACCEL].dropped_abnormal == 2);
    /* magnetometer quality */
    giii_sensors_subscribe(&s_s, 2, GIII_SENSOR_MAG, 10, 0, &mag, why, sizeof(why));
    float earth[4] = {30, 0, -30, 0};
    float magnet[4] = {300, 0, 0, 0};
    giii_sensors_push(&s_s, GIII_SENSOR_MAG, 100000, earth, 0);
    CHECK(s_recs[s_nrec - 1].s.quality == GIII_SQ_LOW); /* uncalibrated next to the case magnet */
    giii_sensors_push(&s_s, GIII_SENSOR_MAG, 200000, magnet, 0);
    CHECK(s_recs[s_nrec - 1].s.quality == GIII_SQ_UNRELIABLE);
    giii_calib_t mc = {
        .magic = 0x4C414347u, .version = 1, .sensor = GIII_SENSOR_MAG, .scale = {1, 1, 1}};
    giii_sensors_calibrate(&s_s, &mc);
    giii_sensors_push(&s_s, GIII_SENSOR_MAG, 300000, earth, 0);
    CHECK(s_recs[s_nrec - 1].s.quality == GIII_SQ_GOOD);
    float level[3] = {0, 0, G};
    float north[3] = {30, 0, -30};
    float east[3] = {0, -30, -30};
    CHECK(NEAR(giii_heading_deg(north, level), 0.0f, 0.5f));
    CHECK(NEAR(giii_heading_deg(east, level), 90.0f, 0.5f));
}

static void test_faults_and_retry(void)
{
    svc_setup();
    uint16_t a, o;
    char why[64];
    giii_sensors_subscribe(&s_s, 1, GIII_SENSOR_ACCEL, 50, 0, &a, why, sizeof(why));
    giii_sensors_subscribe(&s_s, 2, GIII_SENSOR_ORIENTATION, 50, 0, &o, why, sizeof(why));
    CHECK(s_rate[GIII_SENSOR_GYRO] == 50 && s_rate[GIII_SENSOR_MAG] == 25);
    giii_sensors_fault(&s_s, GIII_SENSOR_ACCEL, GIII_ERR_TIMEOUT, 1000000);
    CHECK(s_nrec == 2 && s_recs[0].s.quality == GIII_SQ_UNAVAILABLE &&
          s_recs[1].s.sensor == GIII_SENSOR_ORIENTATION);
    giii_sensors_fault(&s_s, GIII_SENSOR_ACCEL, GIII_ERR_TIMEOUT, 1100000);
    CHECK(s_nrec == 2); /* reported once */
    CHECK(s_rate[GIII_SENSOR_ACCEL] == 0);
    s_hw_fail = true;
    giii_sensors_tick(&s_s, 6100000);
    CHECK(s_s.st[GIII_SENSOR_ACCEL].quality == GIII_SQ_UNAVAILABLE);
    s_hw_fail = false;
    giii_sensors_tick(&s_s, 9000000);
    CHECK(s_s.st[GIII_SENSOR_ACCEL].quality == GIII_SQ_UNAVAILABLE); /* waits for the next retry */
    giii_sensors_tick(&s_s, 11200000);
    CHECK(s_s.st[GIII_SENSOR_ACCEL].quality == GIII_SQ_GOOD && s_rate[GIII_SENSOR_ACCEL] == 50);
}

static void test_events(void)
{
    svc_setup();
    uint16_t ev;
    CHECK(giii_sensors_subscribe_events(&s_s, 1,
                                        (1u << GIII_SEV_SHAKE) | (1u << GIII_SEV_TILT) |
                                            (1u << GIII_SEV_FACE_DOWN) | (1u << GIII_SEV_FACE_UP) |
                                            (1u << GIII_SEV_PROX_NEAR) | (1u << GIII_SEV_PROX_FAR),
                                        &ev) == GIII_OK);
    CHECK(s_rate[GIII_SENSOR_ACCEL] == 50 && s_rate[GIII_SENSOR_PROXIMITY] == 10);
    int64_t t = 1000000;
    float flat[4] = {0, 0, G, 0};
    float jolt[4] = {0, 0, 3.5f * G, 0};
    push_n(GIII_SENSOR_ACCEL, 5, &t, 20000, flat);
    for (int i = 0; i < 3; i++) {
        push_n(GIII_SENSOR_ACCEL, 1, &t, 20000, jolt);
        push_n(GIII_SENSOR_ACCEL, 2, &t, 20000, flat);
    }
    CHECK(s_events[GIII_SEV_SHAKE] == 1);
    for (int i = 0; i < 3; i++) { /* within the cool-down: no second shake */
        push_n(GIII_SENSOR_ACCEL, 1, &t, 20000, jolt);
        push_n(GIII_SENSOR_ACCEL, 2, &t, 20000, flat);
    }
    CHECK(s_events[GIII_SEV_SHAKE] == 1);
    /* tilt right: right edge down, "up" leans to -x */
    float right[4] = {-G * 0.5f, 0, G * 0.866f, 0};
    float slight[4] = {-G * 0.34f, 0, G * 0.94f, 0}; /* 20 deg: inside the hysteresis */
    push_n(GIII_SENSOR_ACCEL, 1, &t, 20000, right);
    CHECK(s_events[GIII_SEV_TILT] == 1 && s_last_event_value == GIII_TILT_RIGHT);
    push_n(GIII_SENSOR_ACCEL, 1, &t, 20000, slight);
    CHECK(s_events[GIII_SEV_TILT] == 1);
    push_n(GIII_SENSOR_ACCEL, 1, &t, 20000, flat);
    CHECK(s_events[GIII_SEV_TILT] == 2 && s_last_event_value == GIII_TILT_LEVEL);
    float down[4] = {0, 0, -G, 0};
    push_n(GIII_SENSOR_ACCEL, 1, &t, 20000, down);
    push_n(GIII_SENSOR_ACCEL, 1, &t, 20000, flat);
    CHECK(s_events[GIII_SEV_FACE_DOWN] == 1 && s_events[GIII_SEV_FACE_UP] == 1);
    /* proximity with hysteresis and owner thresholds */
    giii_sensors_proximity_thresholds(&s_s, 800, 300);
    float p[4] = {700, 0, 0, 0};
    push_n(GIII_SENSOR_PROXIMITY, 1, &t, 100000, p);
    CHECK(s_events[GIII_SEV_PROX_NEAR] == 0);
    p[0] = 900;
    push_n(GIII_SENSOR_PROXIMITY, 1, &t, 100000, p);
    p[0] = 500;
    push_n(GIII_SENSOR_PROXIMITY, 1, &t, 100000, p);
    CHECK(s_events[GIII_SEV_PROX_NEAR] == 1 && s_events[GIII_SEV_PROX_FAR] == 0);
    p[0] = 200;
    push_n(GIII_SENSOR_PROXIMITY, 1, &t, 100000, p);
    CHECK(s_events[GIII_SEV_PROX_FAR] == 1);
    giii_sensors_unsubscribe(&s_s, 1, ev);
    CHECK(s_rate[GIII_SENSOR_ACCEL] == 0 && s_rate[GIII_SENSOR_PROXIMITY] == 0);
}

static void test_autobrightness(void)
{
    svc_setup();
    giii_sensors_autobrightness(&s_s, true);
    CHECK(s_rate[GIII_SENSOR_LIGHT] == 2); /* the OS feature alone keeps it running, slowly */
    int64_t t = 0;
    float dark[4] = {1, 0, 0, 0};
    float office[4] = {300, 0, 0, 0};
    float sun[4] = {50000, 0, 0, 0};
    push_n(GIII_SENSOR_LIGHT, 1, &t, 500000, dark);
    CHECK(s_bright == 20);
    uint8_t prev = s_bright;
    for (int i = 0; i < 20; i++) {
        push_n(GIII_SENSOR_LIGHT, 1, &t, 500000, office);
        CHECK(s_bright >= prev); /* smoothed: rises, never overshoots */
        prev = s_bright;
    }
    CHECK(s_bright > 130 && s_bright < 200);
    for (int i = 0; i < 30; i++) {
        push_n(GIII_SENSOR_LIGHT, 1, &t, 500000, sun);
    }
    CHECK(s_bright >= 250);
    int calls = s_bright_calls;
    push_n(GIII_SENSOR_LIGHT, 1, &t, 500000, sun);
    CHECK(s_bright_calls == calls); /* no change, no call */
    giii_sensors_autobrightness(&s_s, false);
    CHECK(s_rate[GIII_SENSOR_LIGHT] == 0);
}

static void test_orientation(void)
{
    svc_setup();
    uint16_t o;
    char why[64];
    CHECK(giii_sensors_subscribe(&s_s, 1, GIII_SENSOR_ORIENTATION, 100, 0, &o, why, sizeof(why)) ==
          GIII_OK);
    CHECK(s_rate[GIII_SENSOR_ACCEL] == 100 && s_rate[GIII_SENSOR_GYRO] == 100);
    int64_t t = 0;
    float g[4] = {0, 0, G, 0};
    float spin[4] = {0, 0, 1.0f, 0}; /* 1 rad/s about z */
    for (int i = 0; i < 100; i++) {
        giii_sensors_push(&s_s, GIII_SENSOR_GYRO, t, spin, 0);
        giii_sensors_push(&s_s, GIII_SENSOR_ACCEL, t, g, 0);
        t += 10000;
    }
    const giii_sensor_sample_t *q = &s_recs[s_nrec - 1].s;
    CHECK(q->sensor == GIII_SENSOR_ORIENTATION && q->quality == GIII_SQ_LOW); /* no trusted mag */
    float yaw = 2.0f * atan2f(q->v[3], q->v[0]);
    CHECK(NEAR(yaw, 0.99f, 0.03f));
    float n = q->v[0] * q->v[0] + q->v[1] * q->v[1] + q->v[2] * q->v[2] + q->v[3] * q->v[3];
    CHECK(NEAR(n, 1.0f, 1e-4f));
    giii_fusion_t bad = giii_fusion_mahony;
    bad.state_size = 1000;
    CHECK(giii_sensors_fusion(&s_s, &bad) == GIII_ERR_INVALID_ARG);
}

static const uint8_t k_dev[8] = {0x24, 0x0A, 0xC4, 1, 2, 3, 0, 0};

static void test_calibration_records_and_wizards(void)
{
    giii_wizard_t w;
    giii_wizard_start(&w, GIII_SENSOR_GYRO, 50, k_dev, 1791158400);
    float acc[3] = {0, 0, G};
    float bias[3] = {0.01f, -0.02f, 0.005f};
    float moved[3] = {0.8f, 0, 0};
    for (int i = 0; i < 30; i++) {
        CHECK(giii_wizard_feed(&w, bias, acc) == GIII_WIZ_COLLECTING);
    }
    CHECK(giii_wizard_feed(&w, moved, acc) == GIII_WIZ_MOVED); /* restarted */
    uint8_t st = 0;
    for (int i = 0; i < 50; i++) {
        st = giii_wizard_feed(&w, bias, acc);
    }
    CHECK(st == GIII_WIZ_DONE && NEAR(w.result.offset[1], -0.02f, 1e-6f));
    CHECK(w.result.device_specific && memcmp(w.result.device_id, k_dev, 8) == 0);

    /* accelerometer: six faces with offset +0.2 and scale 1.02 on each axis */
    giii_wizard_start(&w, GIII_SENSOR_ACCEL, 20, k_dev, 0);
    for (int face = 0; face < 6; face++) {
        float v[3] = {0.2f, 0.2f, 0.2f};
        int axis = face / 2;
        v[axis] = (face % 2 ? -1.0f : 1.0f) * G * 1.02f + 0.2f;
        for (int i = 0; i < 20; i++) {
            st = giii_wizard_feed(&w, v, NULL);
        }
        CHECK(st == (face == 5 ? GIII_WIZ_DONE : GIII_WIZ_NEXT));
        if (face < 5) {
            CHECK(giii_wizard_feed(&w, v, NULL) == GIII_WIZ_NEXT); /* same face again */
        }
    }
    CHECK(NEAR(w.result.offset[2], 0.2f, 1e-4f) && NEAR(w.result.scale[0], 1.0f / 1.02f, 1e-4f));

    /* magnetometer: points on a sphere around (20, -10, 5), radius 40 */
    giii_wizard_start(&w, GIII_SENSOR_MAG, 200, k_dev, 0);
    st = GIII_WIZ_COLLECTING;
    for (int i = 0; i < 400 && st != GIII_WIZ_DONE; i++) {
        float th = (float)i * 0.37f;
        float ph = (float)i * 0.11f;
        float v[3] = {20 + 40 * cosf(th) * cosf(ph), -10 + 40 * sinf(th) * cosf(ph),
                      5 + 40 * sinf(ph)};
        st = giii_wizard_feed(&w, v, NULL);
    }
    CHECK(st == GIII_WIZ_DONE && NEAR(w.result.offset[0], 20.0f, 1.5f) &&
          NEAR(w.result.offset[1], -10.0f, 1.5f) && w.result.quality == GIII_SQ_GOOD);

    /* records: per device, never exported by default */
    uint8_t buf[64];
    size_t n = giii_calib_save(&w.result, buf, sizeof(buf));
    CHECK(n > 0);
    giii_calib_t back;
    CHECK(giii_calib_load(&back, buf, n, k_dev) == GIII_OK &&
          NEAR(back.offset[0], w.result.offset[0], 0));
    uint8_t other[8] = {9};
    CHECK(giii_calib_load(&back, buf, n, other) == GIII_ERR_INCOMPATIBLE);
    buf[10] ^= 1;
    CHECK(giii_calib_load(&back, buf, n, k_dev) == GIII_ERR_CORRUPT);
    CHECK(!giii_calib_exportable(&w.result, false) && giii_calib_exportable(&w.result, true));
}

static void test_record_and_replay(void)
{
    /* record a shake on the "device" */
    static uint8_t rec[4096];
    size_t used = 0;
    float flat[4] = {0, 0, G, 0};
    float jolt[4] = {0, 0, 3.5f * G, 0};
    int64_t t = 5000000;
    for (int i = 0; i < 12; i++) {
        giii_sensor_sample_t smp = {.sensor = GIII_SENSOR_ACCEL, .t_us = t};
        memcpy(smp.v, (i % 3 == 1) ? jolt : flat, sizeof(smp.v));
        used += giii_sensor_rec_append(rec, sizeof(rec), used, &smp);
        t += 20000;
    }
    CHECK(used == 12 * GIII_SENSOR_REC_BYTES);
    CHECK(giii_sensor_rec_append(rec, used, used, NULL) == 0);
    /* and replay it on the host: the app logic sees the same shake */
    svc_setup();
    uint16_t ev, a;
    char why[64];
    giii_sensors_subscribe_events(&s_s, 1, 1u << GIII_SEV_SHAKE, &ev);
    giii_sensors_subscribe(&s_s, 1, GIII_SENSOR_ACCEL, 50, 0, &a, why, sizeof(why));
    CHECK(giii_sensor_replay(&s_s, rec, used, 100) == 12);
    CHECK(s_events[GIII_SEV_SHAKE] == 1);
    CHECK((s_recs[0].s.flags & GIII_SF_SIMULATED) && s_recs[0].s.t_us == 100);
    CHECK(giii_sensor_replay(&s_s, rec, GIII_SENSOR_REC_BYTES - 1, 0) == 0);
}

int main(void)
{
    RUN(test_bmi270);
    RUN(test_bmm150_compensation);
    RUN(test_ltr553);
    RUN(test_rates_are_shared);
    RUN(test_values_quality_frames);
    RUN(test_faults_and_retry);
    RUN(test_events);
    RUN(test_autobrightness);
    RUN(test_orientation);
    RUN(test_calibration_records_and_wizards);
    RUN(test_record_and_replay);
    TEST_EXIT();
}
