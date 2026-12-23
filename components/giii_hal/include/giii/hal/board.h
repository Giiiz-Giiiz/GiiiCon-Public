/*
 * Board description and bring-up (#4): what this unit actually has, in which
 * state, and which signals are shared. Apps query features through
 * giii_board_feature(); UNSUPPORTED (not on this board/variant) and
 * UNAVAILABLE (fitted but failing / powered off) are kept distinct.
 */
#pragma once

#include "giii/core/supervisor.h"
#include "giii/hal/drivers.h"
#include "giii/hal/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_BOARD_UNKNOWN = 0,
    GIII_BOARD_CORES3 = 1,           /* GC0308 camera answers */
    GIII_BOARD_CORES3_NO_CAMERA = 2, /* same base board without the camera (CoreS3 SE) */
} giii_board_variant_t;

typedef enum {
    GIII_LCD_UNKNOWN = 0,
    GIII_LCD_ILI9342C = 1,
    GIII_LCD_ILI9342E = 2, /* fitted to units made from 2026-08 on (#4) */
} giii_lcd_variant_t;

typedef enum {
    GIII_HW_PMIC = 0, /* AXP2101 */
    GIII_HW_IOEXP,    /* AW9523B */
    GIII_HW_TOUCH,    /* FT6336 */
    GIII_HW_RTC,      /* BM8563 */
    GIII_HW_IMU,      /* BMI270 */
    GIII_HW_MAG,      /* BMM150 behind the BMI270 aux bus */
    GIII_HW_LIGHT,    /* LTR-553ALS (ambient light + proximity) */
    GIII_HW_CAMERA,   /* GC0308 (SCCB) */
    GIII_HW_AMP,      /* AW88298 */
    GIII_HW_ADC,      /* ES7210 (2 mics) */
    GIII_HW_COUNT
} giii_hw_t;

typedef struct {
    const char *signal;
    int8_t gpio;        /* -1: via the IO expander / PMIC */
    const char *owner;  /* HAL driver that owns the pin */
    const char *shared; /* NULL or what else uses it */
} giii_pin_t;

typedef struct {
    const char *what;
    const char *rule;
} giii_conflict_t;

typedef struct {
    giii_board_variant_t variant;
    giii_lcd_variant_t lcd;
    giii_i2c_dev_t dev[GIII_HW_COUNT];
    bool probed;
} giii_board_t;

/* Applies the power-up sequence (IO expander, PMIC rails) and probes every device. */
giii_err_t giii_board_probe(giii_board_t *b, giii_i2c_bus_t *internal_bus);
giii_feature_status_t giii_board_feature(void *board, const char *feature);
const char *giii_board_variant_name(giii_board_variant_t v);
const char *giii_hw_name(giii_hw_t h);

/* Static description (from M5Stack's board support, not yet verified on hardware). */
const giii_pin_t *giii_board_pins(size_t *count);
const giii_conflict_t *giii_board_conflicts(size_t *count);

#ifdef __cplusplus
}
#endif
