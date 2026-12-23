#include "giii/hal/drivers.h"

giii_err_t giii_ft6336_init(giii_i2c_dev_t *d)
{
    if (giii_i2c_probe(d, -1, 0) != GIII_DEV_OK) {
        return GIII_ERR_UNAVAILABLE;
    }
    uint8_t ids[6];
    giii_err_t err = giii_i2c_write8(d, 0x00, 0x00); /* working mode */
    if (err == GIII_OK) {
        err = giii_i2c_read(d, 0xA3, ids, sizeof(ids)); /* cipher .. vendor id */
    }
    if (err == GIII_OK && ids[5] == 0) {
        d->status = GIII_DEV_WRONG_ID;
        return GIII_ERR_UNAVAILABLE;
    }
    if (err == GIII_OK)
        err = giii_i2c_write8(d, 0xA4, 0x00); /* INT polling mode */
    /* Stay in active mode: left to itself the controller drops to monitor mode after a few
     * idle seconds, and polled over I2C it may then stop reporting contacts (seen on the
     * CoreS3 Lite: power mode 0x01, no touches, until its reset line is pulsed). */
    if (err == GIII_OK)
        err = giii_i2c_write8(d, 0x86, 0x00); /* CTRL: no automatic monitor mode */
    if (err == GIII_OK)
        err = giii_i2c_write8(d, 0xA5, 0x00); /* power mode: active */
    return err;
}

/* True when the controller left active mode (monitor or hibernate). */
bool giii_ft6336_asleep(giii_i2c_dev_t *d)
{
    uint8_t mode = 0;
    return giii_i2c_read(d, 0xA5, &mode, 1) == GIII_OK && mode != 0x00;
}

int giii_ft6336_read(giii_i2c_dev_t *d, giii_touch_point_t *pts, int max)
{
    uint8_t b[1 + 6 * GIII_TOUCH_MAX_POINTS];
    if (giii_i2c_read(d, 0x02, b, sizeof(b)) != GIII_OK) {
        return 0;
    }
    int n = b[0] & 0x0F;
    if (n > GIII_TOUCH_MAX_POINTS) {
        n = 0; /* 0x0F during power-up: not a real count */
    }
    if (n > max) {
        n = max;
    }
    for (int i = 0; i < n; i++) {
        const uint8_t *p = &b[1 + 6 * i];
        pts[i].event = p[0] >> 6;
        pts[i].x = (uint16_t)(((p[0] & 0x0F) << 8) | p[1]);
        pts[i].y = (uint16_t)(((p[2] & 0x0F) << 8) | p[3]);
        pts[i].id = p[2] >> 4;
    }
    return n;
}
