#include "giii/hal/drivers.h"

giii_err_t giii_aw9523_init_cores3(giii_i2c_dev_t *d)
{
    if (giii_i2c_probe(d, 0x10, GIII_AW9523_ID) != GIII_DEV_OK) {
        return GIII_ERR_UNAVAILABLE;
    }
    /*
     * Same values M5GFX applies at power-up. 5V bus output (P0_1) stays off: the
     * OS turns it on only when the owner/app asks for external power (#26).
     */
    static const uint8_t seq[][2] = {
        {0x04, 0x18}, /* CONFIG_P0: P0_3, P0_4 inputs */
        {0x05, 0x0C}, /* CONFIG_P1: P1_2 (touch INT), P1_3 inputs */
        {0x11, 0x10}, /* GCR: port 0 push-pull */
        {0x12, 0xFF}, /* LEDMODE_P0: GPIO mode */
        {0x13, 0xFF}, /* LEDMODE_P1: GPIO mode */
    };
    giii_err_t err = giii_i2c_update8(d, 0x02, 0x05, 0x05); /* P0_0, P0_2 high (as M5GFX) */
    if (err == GIII_OK) {
        err = giii_i2c_update8(d, 0x03, 0x83, 0x83); /* P1_0, LCD_RST high, boost on */
    }
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]) && err == GIII_OK; i++) {
        err = giii_i2c_write8(d, seq[i][0], seq[i][1]);
    }
    return err;
}

giii_err_t giii_aw9523_set(giii_i2c_dev_t *d, int port, uint8_t mask, bool on)
{
    if (port != 0 && port != 1) {
        return GIII_ERR_INVALID_ARG;
    }
    return giii_i2c_update8(d, (uint8_t)(0x02 + port), mask, on ? mask : 0);
}

giii_err_t giii_aw9523_get_inputs(giii_i2c_dev_t *d, uint8_t *p0, uint8_t *p1)
{
    /* Reading 0x00 and 0x01 also clears the latched interrupt of each port. */
    giii_err_t err = giii_i2c_read8(d, 0x00, p0);
    return err == GIII_OK ? giii_i2c_read8(d, 0x01, p1) : err;
}
