#include <math.h>
#include <string.h>

#include "giii/sensor/chips.h"

#define TRY(x)                                                                                     \
    do {                                                                                           \
        giii_err_t e_ = (x);                                                                       \
        if (e_ != GIII_OK) {                                                                       \
            return e_;                                                                             \
        }                                                                                          \
    } while (0)

static void wait(const giii_bmi270_t *b, uint32_t ms)
{
    if (b->delay != NULL) {
        b->delay(ms);
    }
}

/* --- BMI270 ------------------------------------------------------------------------ */

#define BMI_CHIP_ID 0x00
#define BMI_AUX_DATA 0x04
#define BMI_ACC_DATA 0x0C
#define BMI_INTERNAL_STATUS 0x21
#define BMI_ACC_CONF 0x40
#define BMI_ACC_RANGE 0x41
#define BMI_GYR_CONF 0x42
#define BMI_GYR_RANGE 0x43
#define BMI_AUX_DEV_ID 0x4B
#define BMI_AUX_IF_CONF 0x4C
#define BMI_AUX_RD_ADDR 0x4D
#define BMI_AUX_WR_ADDR 0x4E
#define BMI_AUX_WR_DATA 0x4F
#define BMI_INIT_CTRL 0x59
#define BMI_INIT_ADDR_0 0x5B
#define BMI_INIT_DATA 0x5E
#define BMI_IF_CONF 0x6B
#define BMI_PWR_CONF 0x7C
#define BMI_PWR_CTRL 0x7D

#define PWR_AUX 0x01
#define PWR_GYR 0x02
#define PWR_ACC 0x04
#define PWR_TEMP 0x08

giii_err_t giii_bmi270_init(giii_bmi270_t *b, giii_i2c_dev_t *dev, giii_delay_ms_fn delay)
{
    memset(b, 0, sizeof(*b));
    b->dev = dev;
    b->delay = delay;
    uint8_t id = 0;
    TRY(giii_i2c_read8(dev, BMI_CHIP_ID, &id));
    if (id != GIII_BMI270_CHIP_ID) {
        dev->status = GIII_DEV_WRONG_ID;
        return GIII_ERR_UNAVAILABLE;
    }
    TRY(giii_i2c_write8(dev, BMI_PWR_CONF, 0x00)); /* advanced power save off for the upload */
    wait(b, 1);
    TRY(giii_i2c_write8(dev, BMI_INIT_CTRL, 0x00));
    for (size_t i = 0; i < sizeof(giii_bmi270_config); i += 32) {
        /* INIT_ADDR counts 16-bit words: addr_0 = low 4 bits, addr_1 = the rest */
        uint8_t addr[2] = {(uint8_t)((i / 2) & 0x0F), (uint8_t)((i / 2) >> 4)};
        TRY(giii_i2c_write(dev, BMI_INIT_ADDR_0, addr, 2));
        TRY(giii_i2c_write(dev, BMI_INIT_DATA, &giii_bmi270_config[i], 32));
    }
    TRY(giii_i2c_write8(dev, BMI_INIT_CTRL, 0x01));
    wait(b, 25);
    uint8_t st = 0;
    TRY(giii_i2c_read8(dev, BMI_INTERNAL_STATUS, &st));
    if ((st & 0x0F) != 0x01) {
        return GIII_ERR_IO; /* microcode not accepted */
    }
    TRY(giii_i2c_write8(dev, BMI_ACC_RANGE, 0x01)); /* +-4 g */
    TRY(giii_i2c_write8(dev, BMI_GYR_RANGE, 0x00)); /* +-2000 dps */
    b->acc_range_g = 4;
    b->gyr_range_dps = 2000;
    b->pwr_ctrl = 0;
    TRY(giii_i2c_write8(dev, BMI_PWR_CTRL, 0));
    return GIII_OK;
}

/* ODR codes 0x05..0x0C = 12.5 .. 1600 Hz (doubling). */
static uint8_t odr_code(uint16_t hz, uint16_t max_hz, uint16_t *actual)
{
    static const uint16_t rates[] = {12, 25, 50, 100, 200, 400, 800, 1600};
    uint8_t code = 0x05;
    uint16_t r = rates[0];
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        if (rates[i] > max_hz) {
            break;
        }
        code = (uint8_t)(0x05 + i);
        r = rates[i];
        if (rates[i] >= hz) {
            break;
        }
    }
    *actual = r;
    return code;
}

static giii_err_t power(giii_bmi270_t *b, uint8_t bit, bool on)
{
    uint8_t v = on ? (uint8_t)(b->pwr_ctrl | bit) : (uint8_t)(b->pwr_ctrl & ~bit);
    if (v == b->pwr_ctrl) {
        return GIII_OK;
    }
    TRY(giii_i2c_write8(b->dev, BMI_PWR_CTRL, v));
    b->pwr_ctrl = v;
    return GIII_OK;
}

giii_err_t giii_bmi270_accel(giii_bmi270_t *b, uint16_t hz, uint16_t *actual)
{
    *actual = 0;
    if (hz == 0) {
        return power(b, PWR_ACC, false);
    }
    uint8_t code = odr_code(hz, 1600, actual);
    TRY(giii_i2c_write8(b->dev, BMI_ACC_CONF,
                        (uint8_t)(0xA0 | code))); /* filter perf, normal bwp */
    return power(b, PWR_ACC, true);
}

giii_err_t giii_bmi270_gyro(giii_bmi270_t *b, uint16_t hz, uint16_t *actual)
{
    *actual = 0;
    if (hz == 0) {
        return power(b, PWR_GYR, false);
    }
    uint8_t code = odr_code(hz < 25 ? 25 : hz, 1600, actual);
    TRY(giii_i2c_write8(b->dev, BMI_GYR_CONF, (uint8_t)(0xA0 | code)));
    return power(b, PWR_GYR, true);
}

static int16_t le16(const uint8_t *p)
{
    return (int16_t)(uint16_t)(p[0] | (p[1] << 8));
}

giii_err_t giii_bmi270_read(giii_bmi270_t *b, int16_t acc[3], int16_t gyr[3], uint32_t *sensortime)
{
    uint8_t buf[15];
    TRY(giii_i2c_read(b->dev, BMI_ACC_DATA, buf, sizeof(buf)));
    for (int i = 0; i < 3; i++) {
        acc[i] = le16(&buf[(size_t)i * 2]);
        gyr[i] = le16(&buf[6 + (size_t)i * 2]);
    }
    if (sensortime != NULL) {
        *sensortime = (uint32_t)buf[12] | ((uint32_t)buf[13] << 8) | ((uint32_t)buf[14] << 16);
    }
    return GIII_OK;
}

float giii_bmi270_acc_ms2(const giii_bmi270_t *b, int16_t raw)
{
    return (float)raw * (float)b->acc_range_g * 9.80665f / 32768.0f;
}

float giii_bmi270_gyr_rads(const giii_bmi270_t *b, int16_t raw)
{
    return (float)raw * (float)b->gyr_range_dps / 32768.0f * 0.0174532925f;
}

giii_err_t giii_bmi270_aux_enable(giii_bmi270_t *b, uint8_t aux_addr)
{
    TRY(power(b, PWR_AUX, true));
    TRY(giii_i2c_write8(b->dev, BMI_IF_CONF, 0x20)); /* aux interface on */
    TRY(giii_i2c_write8(b->dev, BMI_AUX_DEV_ID, (uint8_t)(aux_addr << 1)));
    TRY(giii_i2c_write8(b->dev, BMI_AUX_IF_CONF, 0x83)); /* manual mode, 8-byte reads */
    b->aux_ready = true;
    return GIII_OK;
}

giii_err_t giii_bmi270_aux_write(giii_bmi270_t *b, uint8_t reg, uint8_t v)
{
    if (!b->aux_ready) {
        return GIII_ERR_STATE;
    }
    TRY(giii_i2c_write8(b->dev, BMI_AUX_WR_DATA, v));
    TRY(giii_i2c_write8(b->dev, BMI_AUX_WR_ADDR,
                        reg)); /* writing the address starts the transfer */
    wait(b, 1);
    return GIII_OK;
}

giii_err_t giii_bmi270_aux_read(giii_bmi270_t *b, uint8_t reg, uint8_t *buf, uint8_t n)
{
    if (!b->aux_ready || n == 0 || n > 8) {
        return GIII_ERR_INVALID_ARG;
    }
    TRY(giii_i2c_write8(b->dev, BMI_AUX_RD_ADDR, reg));
    wait(b, 1);
    return giii_i2c_read(b->dev, BMI_AUX_DATA, buf, n);
}

/* --- BMM150 -------------------------------------------------------------------------- */

giii_err_t giii_bmm150_init(giii_bmm150_t *m, giii_bmi270_t *host)
{
    memset(m, 0, sizeof(*m));
    m->host = host;
    TRY(giii_bmi270_aux_enable(host, GIII_BMM150_ADDR));
    TRY(giii_bmi270_aux_write(host, 0x4B, 0x01)); /* power control: on */
    wait(host, 3);
    uint8_t id = 0;
    TRY(giii_bmi270_aux_read(host, 0x40, &id, 1));
    if (id != GIII_BMM150_CHIP_ID) {
        return GIII_ERR_UNAVAILABLE;
    }
    uint8_t t[24];
    TRY(giii_bmi270_aux_read(host, 0x5D, &t[0], 8));  /* 0x5D..0x64 */
    TRY(giii_bmi270_aux_read(host, 0x65, &t[8], 8));  /* 0x65..0x6C */
    TRY(giii_bmi270_aux_read(host, 0x6D, &t[16], 5)); /* 0x6D..0x71 */
    giii_bmm150_trim_t *tr = &m->trim;
    tr->x1 = (int8_t)t[0];                                  /* 0x5D */
    tr->y1 = (int8_t)t[1];                                  /* 0x5E */
    tr->z4 = (int16_t)(uint16_t)(t[5] | (t[6] << 8));       /* 0x62 */
    tr->x2 = (int8_t)t[7];                                  /* 0x64 */
    tr->y2 = (int8_t)t[8];                                  /* 0x65 */
    tr->z2 = (int16_t)(uint16_t)(t[11] | (t[12] << 8));     /* 0x68 */
    tr->z1 = (uint16_t)(t[13] | (t[14] << 8));              /* 0x6A */
    tr->xyz1 = (uint16_t)((t[15] | (t[16] << 8)) & 0x7FFF); /* 0x6C */
    tr->z3 = (int16_t)(uint16_t)(t[17] | (t[18] << 8));     /* 0x6E */
    tr->xy2 = (int8_t)t[19];                                /* 0x70 */
    tr->xy1 = t[20];                                        /* 0x71 */
    TRY(giii_bmi270_aux_write(host, 0x51, 0x04));           /* XY repetitions: regular preset */
    TRY(giii_bmi270_aux_write(host, 0x52, 0x0E));           /* Z repetitions */
    TRY(giii_bmi270_aux_write(host, 0x4C, 0x00));           /* normal mode, 10 Hz */
    return GIII_OK;
}

bool giii_bmm150_compensate(const giii_bmm150_trim_t *t, int16_t x, int16_t y, int16_t z,
                            uint16_t rhall, float ut[3])
{
    if (x == -4096 || y == -4096 || z == -16384 || rhall == 0 || t->xyz1 == 0 || t->z1 == 0 ||
        t->z2 == 0) {
        return false; /* overflow or untrimmed part */
    }
    float c0 = (float)t->xyz1 * 16384.0f / (float)rhall;
    float r = c0 - 16384.0f;
    float xy = (float)t->xy2 * (r * r / 268435456.0f) + r * (float)t->xy1 / 16384.0f;
    float px = ((float)x * ((xy + 256.0f) * ((float)t->x2 + 160.0f))) / 8192.0f;
    ut[0] = (px + (float)t->x1 * 8.0f) / 16.0f;
    float py = ((float)y * ((xy + 256.0f) * ((float)t->y2 + 160.0f))) / 8192.0f;
    ut[1] = (py + (float)t->y1 * 8.0f) / 16.0f;
    float z0 = (float)z - (float)t->z4;
    float z1 = (float)rhall - (float)t->xyz1;
    float z2 = (float)t->z3 * z1;
    float z3 = (float)t->z1 * (float)rhall / 32768.0f;
    float z4 = (float)t->z2 + z3;
    ut[2] = ((z0 * 131072.0f - z2) / (z4 * 4.0f)) / 16.0f;
    return isfinite(ut[0]) && isfinite(ut[1]) && isfinite(ut[2]);
}

giii_err_t giii_bmm150_read(giii_bmm150_t *m, float ut[3])
{
    uint8_t d[8];
    TRY(giii_bmi270_aux_read(m->host, 0x42, d, 8));
    if (!(d[6] & 0x01)) {
        return GIII_ERR_AGAIN; /* data ready bit */
    }
    /* left-aligned signed fields: arithmetic shifts keep the sign (13 / 13 / 15 bits) */
    int16_t x = (int16_t)(le16(&d[0]) >> 3);
    int16_t y = (int16_t)(le16(&d[2]) >> 3);
    int16_t z = (int16_t)(le16(&d[4]) >> 1);
    uint16_t rhall = (uint16_t)((d[6] | (d[7] << 8)) >> 2);
    return giii_bmm150_compensate(&m->trim, x, y, z, rhall, ut) ? GIII_OK : GIII_ERR_AGAIN;
}

giii_err_t giii_bmm150_sleep(giii_bmm150_t *m)
{
    return giii_bmi270_aux_write(m->host, 0x4C, 0x06); /* sleep mode */
}

/* --- LTR-553 ------------------------------------------------------------------------- */

giii_err_t giii_ltr553_init(giii_i2c_dev_t *d)
{
    uint8_t id = 0;
    TRY(giii_i2c_read8(d, 0x86, &id));
    if ((id >> 4) != 0x9) {
        d->status = GIII_DEV_WRONG_ID;
        return GIII_ERR_UNAVAILABLE;
    }
    TRY(giii_i2c_write8(d, 0x82, 0x7F)); /* PS LED: 60 kHz, 100 % duty, 100 mA */
    TRY(giii_i2c_write8(d, 0x83, 0x01)); /* 1 pulse */
    TRY(giii_i2c_write8(d, 0x84, 0x02)); /* PS every 100 ms */
    TRY(giii_i2c_write8(d, 0x85, 0x03)); /* ALS 100 ms integration, every 500 ms */
    return giii_ltr553_power(d, false, false);
}

giii_err_t giii_ltr553_power(giii_i2c_dev_t *d, bool als, bool ps)
{
    TRY(giii_i2c_write8(d, 0x80, als ? 0x01 : 0x00)); /* gain 1x */
    return giii_i2c_write8(d, 0x81, ps ? 0x03 : 0x00);
}

float giii_ltr553_lux_from(uint16_t ch0, uint16_t ch1)
{
    uint32_t sum = (uint32_t)ch0 + ch1;
    if (sum == 0) {
        return 0.0f;
    }
    float ratio = (float)ch1 / (float)sum;
    float lux;
    if (ratio < 0.45f) {
        lux = 1.7743f * (float)ch0 + 1.1059f * (float)ch1;
    } else if (ratio < 0.64f) {
        lux = 4.2785f * (float)ch0 - 1.9548f * (float)ch1;
    } else if (ratio < 0.85f) {
        lux = 0.5926f * (float)ch0 + 0.1185f * (float)ch1;
    } else {
        lux = 0.0f;
    }
    return lux < 0.0f ? 0.0f : lux;
}

giii_err_t giii_ltr553_lux(giii_i2c_dev_t *d, float *lux)
{
    uint8_t b[4];
    TRY(giii_i2c_read(d, 0x88, b, sizeof(b))); /* CH1 low/high, CH0 low/high */
    *lux = giii_ltr553_lux_from((uint16_t)(b[2] | (b[3] << 8)), (uint16_t)(b[0] | (b[1] << 8)));
    return GIII_OK;
}

giii_err_t giii_ltr553_ps(giii_i2c_dev_t *d, uint16_t *counts, bool *saturated)
{
    uint8_t b[2];
    TRY(giii_i2c_read(d, 0x8D, b, sizeof(b)));
    *counts = (uint16_t)(b[0] | ((b[1] & 0x07) << 8));
    *saturated = (b[1] & 0x80) != 0;
    return GIII_OK;
}
