#include "giii/hal/drivers.h"

static uint8_t bcd(uint8_t v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static uint8_t unbcd(uint8_t v)
{
    return (uint8_t)((v >> 4) * 10 + (v & 0x0F));
}

giii_err_t giii_bm8563_init(giii_i2c_dev_t *d)
{
    if (giii_i2c_probe(d, -1, 0) != GIII_DEV_OK) {
        return GIII_ERR_UNAVAILABLE;
    }
    giii_err_t err = giii_i2c_write8(d, 0x00, 0x00);              /* normal mode, clock running */
    return err == GIII_OK ? giii_i2c_write8(d, 0x0E, 0x03) : err; /* timer off, 1/60 Hz */
}

giii_err_t giii_bm8563_get(giii_i2c_dev_t *d, giii_rtc_time_t *t, bool *valid)
{
    uint8_t b[7];
    giii_err_t err = giii_i2c_read(d, 0x02, b, 7);
    if (err != GIII_OK) {
        return err;
    }
    *valid = (b[0] & 0x80) == 0; /* VL: voltage low, integrity not guaranteed */
    t->second = unbcd(b[0] & 0x7F);
    t->minute = unbcd(b[1] & 0x7F);
    t->hour = unbcd(b[2] & 0x3F);
    t->day = unbcd(b[3] & 0x3F);
    t->weekday = b[4] & 0x07;
    t->month = unbcd(b[5] & 0x1F);
    t->year = (uint16_t)(2000 + unbcd(b[6]) + ((b[5] & 0x80) ? 100 : 0));
    if (t->second > 59 || t->minute > 59 || t->hour > 23 || t->day < 1 || t->day > 31 ||
        t->month < 1 || t->month > 12) {
        *valid = false; /* garbage after battery loss */
    }
    return GIII_OK;
}

giii_err_t giii_bm8563_set(giii_i2c_dev_t *d, const giii_rtc_time_t *t)
{
    if (t->year < 2000 || t->year > 2199 || t->month < 1 || t->month > 12 || t->day < 1 ||
        t->day > 31 || t->hour > 23 || t->minute > 59 || t->second > 59 || t->weekday > 6) {
        return GIII_ERR_INVALID_ARG;
    }
    uint8_t y = (uint8_t)(t->year % 100);
    uint8_t b[7] = {
        bcd(t->second), /* writing seconds clears VL */
        bcd(t->minute),
        bcd(t->hour),
        bcd(t->day),
        t->weekday,
        (uint8_t)(bcd(t->month) | (t->year >= 2100 ? 0x80 : 0)),
        bcd(y),
    };
    return giii_i2c_write(d, 0x02, b, sizeof(b));
}

giii_err_t giii_bm8563_alarm(giii_i2c_dev_t *d, int hour, int minute)
{
    uint8_t b[4] = {0x80, 0x80, 0x80, 0x80}; /* all fields disabled */
    if (hour >= 0) {
        if (hour > 23 || minute < 0 || minute > 59) {
            return GIII_ERR_INVALID_ARG;
        }
        b[0] = bcd((uint8_t)minute);
        b[1] = bcd((uint8_t)hour);
    }
    giii_err_t err = giii_i2c_write(d, 0x09, b, sizeof(b));
    if (err != GIII_OK) {
        return err;
    }
    /* AIE (bit1) on/off, clear AF (bit3) */
    return giii_i2c_update8(d, 0x01, 0x0A, hour >= 0 ? 0x02 : 0x00);
}

giii_err_t giii_bm8563_alarm_fired(giii_i2c_dev_t *d, bool *fired, bool clear)
{
    uint8_t c2;
    giii_err_t err = giii_i2c_read8(d, 0x01, &c2);
    if (err != GIII_OK) {
        return err;
    }
    *fired = (c2 & 0x08) != 0;
    if (*fired && clear) {
        err = giii_i2c_write8(d, 0x01, (uint8_t)(c2 & ~0x08));
    }
    return err;
}
