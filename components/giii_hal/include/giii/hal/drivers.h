/*
 * Register-level drivers for the CoreS3 Lite's I2C peripherals. Register values
 * and power-on settings follow M5Stack's own board support (M5Unified
 * fd40d58b, M5GFX 0.2.32 c5a3fefa, MIT) and the chip datasheets; see
 * docs/hw/cores3-lite.md. None of this has been checked on hardware yet.
 */
#pragma once

#include <stdint.h>

#include "giii/hal/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- AW9523B IO expander (0x58) ------------------------------------------- */
#define GIII_AW9523_ADDR 0x58
#define GIII_AW9523_ID 0x23
/* Port 0 (output register 0x02) */
#define GIII_AW9523_P0_BUS_EN (1u << 1) /* 5V out to the bus / ports */
#define GIII_AW9523_P0_SPK_EN (1u << 2) /* AW88298 amplifier enable */
#define GIII_AW9523_P0_USB_OTG_EN (1u << 5)
/* Port 1 (output register 0x03) */
#define GIII_AW9523_P1_LCD_RST (1u << 1)
#define GIII_AW9523_P1_TOUCH_INT (1u << 2) /* input; latched INT -> AW9523 INTN -> GPIO21 */
#define GIII_AW9523_P1_BOOST_EN (1u << 7)  /* SY7088 boost */

giii_err_t giii_aw9523_init_cores3(giii_i2c_dev_t *d);
giii_err_t giii_aw9523_set(giii_i2c_dev_t *d, int port, uint8_t mask, bool on);
giii_err_t giii_aw9523_get_inputs(giii_i2c_dev_t *d, uint8_t *p0, uint8_t *p1);

/* --- AXP2101 PMIC (0x34) -------------------------------------------------- */
#define GIII_AXP2101_ADDR 0x34

typedef enum {
    GIII_RAIL_ALDO1 = 0, /* 1.8 V AW88298 */
    GIII_RAIL_ALDO2 = 1, /* 3.3 V ES7210 */
    GIII_RAIL_ALDO3 = 2, /* 3.3 V camera */
    GIII_RAIL_ALDO4 = 3, /* 3.3 V microSD */
    GIII_RAIL_BLDO1 = 4,
    GIII_RAIL_BLDO2 = 5,
    GIII_RAIL_CPUSLDO = 6,
    GIII_RAIL_DLDO1 = 7, /* LCD backlight */
} giii_axp_rail_t;

typedef struct {
    uint16_t vbat_mv;
    uint16_t vbus_mv;
    int8_t percent; /* fuel gauge estimate, -1 if unavailable; not a time-left prediction */
    bool battery_present;
    bool vbus_good;
    int8_t charge; /* 1 charging, 0 standby, -1 discharging */
} giii_power_status_t;

giii_err_t giii_axp2101_init_cores3(giii_i2c_dev_t *d);
giii_err_t giii_axp2101_rail(giii_i2c_dev_t *d, giii_axp_rail_t rail, bool on);
giii_err_t giii_axp2101_set_ldo_mv(giii_i2c_dev_t *d, giii_axp_rail_t rail, uint16_t mv);
/* 0 turns the backlight off; 1..255 maps to DLDO1 2.5..3.3 V like M5GFX. */
giii_err_t giii_axp2101_backlight(giii_i2c_dev_t *d, uint8_t level);
giii_err_t giii_axp2101_status(giii_i2c_dev_t *d, giii_power_status_t *out);
giii_err_t giii_axp2101_power_off(giii_i2c_dev_t *d);

/* Power key (PEK) press latched by the PMIC since the last read (#13: short = HOME). */
typedef enum {
    GIII_PEK_NONE = 0,
    GIII_PEK_SHORT = 1,
    GIII_PEK_LONG = 2,
} giii_pek_t;
giii_err_t giii_axp2101_pek_read(giii_i2c_dev_t *d, giii_pek_t *out);

/* --- BM8563 RTC (0x51, PCF8563-compatible) --------------------------------- */
#define GIII_BM8563_ADDR 0x51

typedef struct {
    uint16_t year; /* 2000..2199 */
    uint8_t month; /* 1..12 */
    uint8_t day;   /* 1..31 */
    uint8_t weekday;
    uint8_t hour, minute, second;
} giii_rtc_time_t;

giii_err_t giii_bm8563_init(giii_i2c_dev_t *d);
/* valid=false when the oscillator stopped (VL flag): the time must not be trusted (#18). */
giii_err_t giii_bm8563_get(giii_i2c_dev_t *d, giii_rtc_time_t *t, bool *valid);
giii_err_t giii_bm8563_set(giii_i2c_dev_t *d, const giii_rtc_time_t *t);
/* Alarm at hour:minute (wakeup source for pet timers etc.), or disable with hour < 0. */
giii_err_t giii_bm8563_alarm(giii_i2c_dev_t *d, int hour, int minute);
giii_err_t giii_bm8563_alarm_fired(giii_i2c_dev_t *d, bool *fired, bool clear);

/* --- FT6336 touch (0x38, FT5x06 family) ----------------------------------- */
#define GIII_FT6336_ADDR 0x38
#define GIII_TOUCH_MAX_POINTS 2

typedef struct {
    uint16_t x, y;
    uint8_t id;
    uint8_t event; /* 0 down, 1 up, 2 contact */
} giii_touch_point_t;

giii_err_t giii_ft6336_init(giii_i2c_dev_t *d);
/* Returns the number of points (0..2). */
int giii_ft6336_read(giii_i2c_dev_t *d, giii_touch_point_t *pts, int max);
bool giii_ft6336_asleep(giii_i2c_dev_t *d);

#ifdef __cplusplus
}
#endif
