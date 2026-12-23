/*
 * Sensor chips on the CoreS3 internal I2C bus (#16):
 *   BMI270 (0x69) accelerometer + gyroscope, with the BMM150 magnetometer
 *   behind its auxiliary interface; LTR-553ALS (0x23) ambient light + proximity.
 * Register values follow the Bosch / Lite-On datasheets and M5Unified
 * (fd40d58b); the BMI270 microcode is Bosch's (third_party/bosch_bmi270).
 * Not verified on hardware yet.
 */
#pragma once

#include <stdint.h>

#include "giii/hal/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*giii_delay_ms_fn)(uint32_t ms);

/* --- BMI270 ------------------------------------------------------------------ */
#define GIII_BMI270_ADDR 0x69
#define GIII_BMI270_CHIP_ID 0x24

extern const uint8_t giii_bmi270_config[8192];

typedef struct {
    giii_i2c_dev_t *dev;
    giii_delay_ms_fn delay;
    uint8_t pwr_ctrl;    /* shadow of PWR_CTRL (0x7D) */
    uint8_t acc_range_g; /* 2, 4, 8, 16 */
    uint16_t gyr_range_dps;
    bool aux_ready;
} giii_bmi270_t;

/* Loads the microcode, checks INTERNAL_STATUS, configures +-4 g / +-2000 dps, sensors off. */
giii_err_t giii_bmi270_init(giii_bmi270_t *b, giii_i2c_dev_t *dev, giii_delay_ms_fn delay);
/* Turns accel / gyro on at the nearest supported rate >= hz (0 = off). Returns the rate used. */
giii_err_t giii_bmi270_accel(giii_bmi270_t *b, uint16_t hz, uint16_t *actual);
giii_err_t giii_bmi270_gyro(giii_bmi270_t *b, uint16_t hz, uint16_t *actual);
/* Raw counts and the 24-bit sensor time (39.0625 us per LSB). */
giii_err_t giii_bmi270_read(giii_bmi270_t *b, int16_t acc[3], int16_t gyr[3], uint32_t *sensortime);
float giii_bmi270_acc_ms2(const giii_bmi270_t *b, int16_t raw);
float giii_bmi270_gyr_rads(const giii_bmi270_t *b, int16_t raw);

/* Auxiliary interface in manual mode (the BMM150 sits behind it). */
giii_err_t giii_bmi270_aux_enable(giii_bmi270_t *b, uint8_t aux_addr);
giii_err_t giii_bmi270_aux_write(giii_bmi270_t *b, uint8_t reg, uint8_t v);
giii_err_t giii_bmi270_aux_read(giii_bmi270_t *b, uint8_t reg, uint8_t *buf, uint8_t n);

/* --- BMM150 (through the BMI270 aux interface) -------------------------------------- */
#define GIII_BMM150_ADDR 0x10
#define GIII_BMM150_CHIP_ID 0x32

typedef struct {
    int8_t x1, y1, x2, y2, xy2;
    uint8_t xy1;
    int16_t z2, z3, z4;
    uint16_t z1, xyz1;
} giii_bmm150_trim_t;

typedef struct {
    giii_bmi270_t *host;
    giii_bmm150_trim_t trim;
} giii_bmm150_t;

giii_err_t giii_bmm150_init(giii_bmm150_t *m, giii_bmi270_t *host);
/* Compensated field in uT; GIII_ERR_AGAIN on an overflow / not-ready reading. */
giii_err_t giii_bmm150_read(giii_bmm150_t *m, float ut[3]);
giii_err_t giii_bmm150_sleep(giii_bmm150_t *m);
/* Bosch's float compensation, exposed for tests (raw x/y 13-bit, z 15-bit, rhall 14-bit). */
bool giii_bmm150_compensate(const giii_bmm150_trim_t *t, int16_t x, int16_t y, int16_t z,
                            uint16_t rhall, float ut[3]);

/* --- LTR-553ALS -------------------------------------------------------------------- */
#define GIII_LTR553_ADDR 0x23

giii_err_t giii_ltr553_init(giii_i2c_dev_t *d);
giii_err_t giii_ltr553_power(giii_i2c_dev_t *d, bool als, bool ps);
/* Lux from the two ALS channels (gain 1x, 100 ms integration), datasheet formula. */
giii_err_t giii_ltr553_lux(giii_i2c_dev_t *d, float *lux);
float giii_ltr553_lux_from(uint16_t ch0, uint16_t ch1);
/* Proximity counts 0..2047; saturated = sunlight / too close to tell. */
giii_err_t giii_ltr553_ps(giii_i2c_dev_t *d, uint16_t *counts, bool *saturated);

#ifdef __cplusplus
}
#endif
