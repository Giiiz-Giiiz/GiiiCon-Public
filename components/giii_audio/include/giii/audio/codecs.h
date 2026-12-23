/*
 * Register setup for the CoreS3's audio chips over the internal I2C bus
 * (#14). Sequences follow M5Unified (fd40d58b, MIT): AW88298 speaker
 * amplifier (0x36, 16-bit big-endian registers) and ES7210 4-channel ADC
 * (0x40; mic 1/2 used, standard I2S, 16-bit). Not verified on hardware yet.
 */
#pragma once

#include "giii/hal/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_AW88298_ADDR 0x36
#define GIII_ES7210_ADDR 0x40

/* Value of AW88298 register 0x06 (I2S config) for a sample rate. */
uint16_t giii_aw88298_rate_reg(uint32_t rate);
giii_err_t giii_aw88298_write(giii_i2c_dev_t *d, uint8_t reg, uint16_t value);
/* Enable: boost off, I2S on, amp on, rate, volume. Disable: I2S off (amp stays configured). */
giii_err_t giii_aw88298_enable(giii_i2c_dev_t *d, uint32_t rate, bool on);

giii_err_t giii_es7210_init(giii_i2c_dev_t *d);
/* step 0..14 in the MICx_GAIN register (M5Unified default 0x0B). */
giii_err_t giii_es7210_gain(giii_i2c_dev_t *d, int mic, uint8_t step);
giii_err_t giii_es7210_power_down(giii_i2c_dev_t *d);

#ifdef __cplusplus
}
#endif
