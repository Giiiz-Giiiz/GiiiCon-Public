#include "giii/hal/drivers.h"

giii_err_t giii_axp2101_init_cores3(giii_i2c_dev_t *d)
{
    if (giii_i2c_probe(d, -1, 0) != GIII_DEV_OK) {
        return GIII_ERR_UNAVAILABLE;
    }
    /* Power-up settings used by M5Unified for the CoreS3 family. */
    giii_err_t err = giii_i2c_update8(d, 0x23, 0x1F, 0x00); /* DCDC1-5 UVP power-off disabled */
    static const uint8_t seq[][2] = {
        {0x90, 0xBF},   /* LDO enable: ALDO1-4, BLDO1-2, DLDO1 (CPUSLDO off) */
        {0x92, 18 - 5}, /* ALDO1 1.8 V (AW88298) */
        {0x93, 33 - 5}, /* ALDO2 3.3 V (ES7210) */
        {0x94, 33 - 5}, /* ALDO3 3.3 V (camera) */
        {0x95, 33 - 5}, /* ALDO4 3.3 V (microSD) */
        {0x27, 0x00},   /* power key: hold 1 s / power off 4 s */
        {0x69, 0x11},   /* charge LED */
        {0x10, 0x30},   /* PMU common config */
        {0x30, 0x0F},   /* ADC channels on (battery / VBUS voltage) */
    };
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]) && err == GIII_OK; i++) {
        err = giii_i2c_write8(d, seq[i][0], seq[i][1]);
    }
    return err;
}

giii_err_t giii_axp2101_rail(giii_i2c_dev_t *d, giii_axp_rail_t rail, bool on)
{
    if ((unsigned)rail > 7) {
        return GIII_ERR_INVALID_ARG;
    }
    uint8_t bit = (uint8_t)(1u << rail);
    return giii_i2c_update8(d, 0x90, bit, on ? bit : 0);
}

giii_err_t giii_axp2101_set_ldo_mv(giii_i2c_dev_t *d, giii_axp_rail_t rail, uint16_t mv)
{
    /* 100 mV steps from 0.5 V: ALDO1-4 at 0x92-0x95, BLDO1-2 at 0x96-0x97, DLDO1 at 0x99. */
    static const uint8_t reg[8] = {0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99};
    if ((unsigned)rail > 7 || mv < 500 || mv > 3500 || rail == GIII_RAIL_CPUSLDO) {
        return GIII_ERR_INVALID_ARG; /* CPUSLDO has a different range and is never touched */
    }
    return giii_i2c_write8(d, reg[rail], (uint8_t)((mv - 500) / 100));
}

giii_err_t giii_axp2101_backlight(giii_i2c_dev_t *d, uint8_t level)
{
    if (level == 0) {
        return giii_axp2101_rail(d, GIII_RAIL_DLDO1, false);
    }
    uint8_t code = (uint8_t)((level + 641) >> 5); /* 20..27: 2.5..3.2 V, as M5GFX */
    giii_err_t err = giii_i2c_write8(d, 0x99, code);
    return err == GIII_OK ? giii_axp2101_rail(d, GIII_RAIL_DLDO1, true) : err;
}

static giii_err_t read14(giii_i2c_dev_t *d, uint8_t reg, uint16_t *out)
{
    uint8_t b[2];
    giii_err_t err = giii_i2c_read(d, reg, b, 2);
    if (err == GIII_OK) {
        *out = (uint16_t)(((b[0] & 0x3F) << 8) | b[1]);
    }
    return err;
}

giii_err_t giii_axp2101_status(giii_i2c_dev_t *d, giii_power_status_t *out)
{
    uint8_t s1, s2, pct;
    giii_err_t err = giii_i2c_read8(d, 0x00, &s1);
    if (err == GIII_OK) {
        err = giii_i2c_read8(d, 0x01, &s2);
    }
    if (err == GIII_OK) {
        err = read14(d, 0x34, &out->vbat_mv);
    }
    if (err == GIII_OK) {
        err = read14(d, 0x38, &out->vbus_mv);
    }
    if (err == GIII_OK) {
        err = giii_i2c_read8(d, 0xA4, &pct);
    }
    if (err != GIII_OK) {
        return err;
    }
    out->vbus_good = (s1 & 0x20) != 0;
    out->battery_present = (s1 & 0x08) != 0;
    if (!out->vbus_good) {
        out->vbus_mv = 0;
    }
    out->percent = -1;
    if (pct <= 100 && out->battery_present) {
        out->percent = (int8_t)pct;
    }
    uint8_t c = (s2 >> 5) & 3;
    out->charge = 0;
    if (c == 1) {
        out->charge = 1;
    } else if (c == 2) {
        out->charge = -1;
    }
    return GIII_OK;
}

giii_err_t giii_axp2101_power_off(giii_i2c_dev_t *d)
{
    return giii_i2c_update8(d, 0x10, 0x01, 0x01);
}

giii_err_t giii_axp2101_pek_read(giii_i2c_dev_t *d, giii_pek_t *out)
{
    /* IRQ status 1 (0x49): bit 3 short press, bit 2 long press; write 1 to clear. */
    uint8_t st = 0;
    *out = GIII_PEK_NONE;
    giii_err_t err = giii_i2c_read8(d, 0x49, &st);
    if (err != GIII_OK) {
        return err;
    }
    st &= 0x0C;
    if (st == 0) {
        return GIII_OK;
    }
    *out = (st & 0x04) ? GIII_PEK_LONG : GIII_PEK_SHORT;
    return giii_i2c_write8(d, 0x49, st);
}
