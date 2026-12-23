/*
 * I2C bus abstraction with a single owner per bus (#4).
 *
 * Drivers never touch the ESP-IDF driver directly; they go through
 * giii_i2c_dev_t, which applies a per-transfer timeout, counts failures and,
 * after repeated failures, recovers the bus and marks the device UNAVAILABLE
 * so a hung peripheral cannot stall the OS. Backends: ESP-IDF i2c_master on
 * the device, and a register-model fake for host tests.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct giii_i2c_bus {
    void *ctx;
    const char *name;
    /* write wn bytes then (repeated start) read rn bytes; either may be 0 */
    giii_err_t (*xfer)(void *ctx, uint8_t addr, const uint8_t *w, size_t wn, uint8_t *r, size_t rn,
                       uint32_t timeout_ms);
    /* clocks out a stuck slave and resets the controller */
    giii_err_t (*recover)(void *ctx);
    uint32_t recoveries;
} giii_i2c_bus_t;

typedef enum {
    GIII_DEV_UNPROBED = 0,
    GIII_DEV_OK = 1,
    GIII_DEV_ABSENT = 2,   /* no ACK at probe: not fitted on this board/variant */
    GIII_DEV_FAILED = 3,   /* was working, now failing: UNAVAILABLE */
    GIII_DEV_WRONG_ID = 4, /* something answers, but not the expected chip */
    GIII_DEV_INDIRECT = 5, /* behind another chip (BMM150 via BMI270 aux); probed by its driver */
} giii_dev_status_t;

typedef struct {
    giii_i2c_bus_t *bus;
    const char *name;
    uint8_t addr;
    uint8_t status; /* giii_dev_status_t */
    uint8_t consecutive_failures;
    uint8_t max_failures; /* before FAILED (default 3) */
    uint32_t timeout_ms;  /* default 20 */
    uint32_t errors;
    uint32_t transfers;
} giii_i2c_dev_t;

void giii_i2c_dev_init(giii_i2c_dev_t *d, giii_i2c_bus_t *bus, const char *name, uint8_t addr);
giii_err_t giii_i2c_xfer(giii_i2c_dev_t *d, const uint8_t *w, size_t wn, uint8_t *r, size_t rn);
giii_err_t giii_i2c_read(giii_i2c_dev_t *d, uint8_t reg, uint8_t *buf, size_t n);
giii_err_t giii_i2c_read8(giii_i2c_dev_t *d, uint8_t reg, uint8_t *v);
giii_err_t giii_i2c_write8(giii_i2c_dev_t *d, uint8_t reg, uint8_t v);
giii_err_t giii_i2c_write(giii_i2c_dev_t *d, uint8_t reg, const uint8_t *buf, size_t n);
giii_err_t giii_i2c_update8(giii_i2c_dev_t *d, uint8_t reg, uint8_t mask, uint8_t value);
/* Probe: ACK check (and optional id register compare); sets status ABSENT/OK/WRONG_ID. */
giii_dev_status_t giii_i2c_probe(giii_i2c_dev_t *d, int id_reg, uint8_t id_value);
/* Re-arms a FAILED device (after a power cycle of its domain). */
void giii_i2c_dev_reset(giii_i2c_dev_t *d);

const char *giii_dev_status_name(giii_dev_status_t s);

/* ESP-IDF backend (device only): one controller, owned by the HAL. */
giii_err_t giii_i2c_esp_open(giii_i2c_bus_t *bus, int port, int sda, int scl, uint32_t hz,
                             const char *name);

/*
 * Fake backend for tests: up to 16 devices, each a 256-byte register file with
 * auto-increment. Hooks let tests model side effects, NACKs or a stuck bus.
 */
typedef struct giii_i2c_fake_dev {
    bool present;
    uint8_t addr;
    uint8_t regs[256];
    uint8_t ptr;
    bool nack;            /* responds with NACK (e.g. powered off) */
    bool stuck;           /* holds SDA low: every transfer times out until recover() */
    uint32_t writes[256]; /* write count per register */
    void (*on_write)(struct giii_i2c_fake_dev *d, uint8_t reg, uint8_t value, void *ctx);
    void (*on_read)(struct giii_i2c_fake_dev *d, uint8_t reg, void *ctx);
    void *ctx;
} giii_i2c_fake_dev_t;

typedef struct {
    giii_i2c_fake_dev_t devs[16];
    uint32_t xfers;
    uint32_t recovers;
    bool recover_fixes_stuck;
} giii_i2c_fake_t;

void giii_i2c_fake_init(giii_i2c_fake_t *f, giii_i2c_bus_t *bus);
giii_i2c_fake_dev_t *giii_i2c_fake_add(giii_i2c_fake_t *f, uint8_t addr);
giii_i2c_fake_dev_t *giii_i2c_fake_get(giii_i2c_fake_t *f, uint8_t addr);

#ifdef __cplusplus
}
#endif
