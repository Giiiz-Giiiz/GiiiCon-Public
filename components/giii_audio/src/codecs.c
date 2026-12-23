#include "giii/audio/codecs.h"

uint16_t giii_aw88298_rate_reg(uint32_t rate)
{
    /* M5Unified: index of the first table entry >= rate / 2205 (rounded), I2SBCK 16*2 */
    static const uint8_t k_tbl[] = {4, 5, 6, 8, 10, 11, 15, 20, 22, 44};
    uint32_t r = (rate + 1102) / 2205;
    uint16_t idx = 0;
    while (idx < sizeof(k_tbl) - 1 && r > k_tbl[idx]) {
        idx++;
    }
    return (uint16_t)(idx | 0x14C0);
}

giii_err_t giii_aw88298_write(giii_i2c_dev_t *d, uint8_t reg, uint16_t value)
{
    uint8_t b[2] = {(uint8_t)(value >> 8), (uint8_t)(value & 0xFF)};
    return giii_i2c_write(d, reg, b, sizeof(b));
}

giii_err_t giii_aw88298_enable(giii_i2c_dev_t *d, uint32_t rate, bool on)
{
    if (!on) {
        return giii_aw88298_write(d, 0x04, 0x4000); /* I2SEN=0 AMPPD=0 PWDN=0 */
    }
    const struct {
        uint8_t reg;
        uint16_t val;
    } seq[] = {
        {0x61, 0x0673}, /* boost mode disabled */
        {0x04, 0x4040}, /* I2SEN=1 AMPPD=0 PWDN=0 */
        {0x05, 0x0008}, /* RMSE=0 HAGCE=0 HDCCE=0 HMUTE=0 */
        {0x06, giii_aw88298_rate_reg(rate)},
        {0x0C, 0x0064}, /* volume */
    };
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        giii_err_t err = giii_aw88298_write(d, seq[i].reg, seq[i].val);
        if (err != GIII_OK) {
            return err;
        }
    }
    return GIII_OK;
}

giii_err_t giii_es7210_init(giii_i2c_dev_t *d)
{
    static const uint8_t seq[][2] = {
        {0x00, 0xFF},                                           /* RESET_CTL */
        {0x00, 0x41}, {0x01, 0x1F},                             /* CLK_ON_OFF */
        {0x06, 0x00},                                           /* DIGITAL_PDN */
        {0x07, 0x20},                                           /* ADC_OSR */
        {0x08, 0x10},                                           /* MODE_CFG */
        {0x09, 0x30},                                           /* TCT0_CHPINI */
        {0x0A, 0x30},                                           /* TCT1_CHPINI */
        {0x20, 0x0A},                                           /* ADC34_HPF2 */
        {0x21, 0x2A},                                           /* ADC34_HPF1 */
        {0x22, 0x0A},                                           /* ADC12_HPF2 */
        {0x23, 0x2A},                                           /* ADC12_HPF1 */
        {0x02, 0xC1}, {0x04, 0x01}, {0x05, 0x00}, {0x11, 0x60}, /* SDP: 16-bit, I2S */
        {0x40, 0x42},                                           /* ANALOG_SYS */
        {0x41, 0x70},                                           /* MICBIAS12 */
        {0x42, 0x70},                                           /* MICBIAS34 */
        {0x43, 0x1B},                                           /* MIC1_GAIN */
        {0x44, 0x1B},                                           /* MIC2_GAIN */
        {0x45, 0x00},                                           /* MIC3_GAIN */
        {0x46, 0x00},                                           /* MIC4_GAIN */
        {0x47, 0x00},                                           /* MIC1_LP */
        {0x48, 0x00},                                           /* MIC2_LP */
        {0x49, 0x00},                                           /* MIC3_LP */
        {0x4A, 0x00},                                           /* MIC4_LP */
        {0x4B, 0x00},                                           /* MIC12_PDN: on */
        {0x4C, 0xFF},                                           /* MIC34_PDN: off (not fitted) */
        {0x01, 0x14},                                           /* CLK_ON_OFF */
    };
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        giii_err_t err = giii_i2c_write8(d, seq[i][0], seq[i][1]);
        if (err != GIII_OK) {
            return err;
        }
    }
    return GIII_OK;
}

giii_err_t giii_es7210_gain(giii_i2c_dev_t *d, int mic, uint8_t step)
{
    if (mic < 1 || mic > 2 || step > 14) {
        return GIII_ERR_INVALID_ARG;
    }
    return giii_i2c_write8(d, (uint8_t)(0x43 + mic - 1), (uint8_t)(0x10 | step));
}

giii_err_t giii_es7210_power_down(giii_i2c_dev_t *d)
{
    /* MIC1/2 power down; datasheet register map, not yet checked on hardware */
    giii_err_t err = giii_i2c_write8(d, 0x4B, 0xFF);
    return err == GIII_OK ? giii_i2c_write8(d, 0x4C, 0xFF) : err;
}
