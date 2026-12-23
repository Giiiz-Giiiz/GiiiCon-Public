#include "giii/hal/i2c.h"

#include <string.h>

void giii_i2c_dev_init(giii_i2c_dev_t *d, giii_i2c_bus_t *bus, const char *name, uint8_t addr)
{
    memset(d, 0, sizeof(*d));
    d->bus = bus;
    d->name = name;
    d->addr = addr;
    d->max_failures = 3;
    d->timeout_ms = 20;
}

void giii_i2c_dev_reset(giii_i2c_dev_t *d)
{
    d->consecutive_failures = 0;
    if (d->status == GIII_DEV_FAILED) {
        d->status = GIII_DEV_OK;
    }
}

giii_err_t giii_i2c_xfer(giii_i2c_dev_t *d, const uint8_t *w, size_t wn, uint8_t *r, size_t rn)
{
    if (d->status == GIII_DEV_FAILED || d->status == GIII_DEV_ABSENT ||
        d->status == GIII_DEV_WRONG_ID) {
        return GIII_ERR_UNAVAILABLE; /* fail fast instead of waiting on a dead chip */
    }
    d->transfers++;
    giii_err_t err = d->bus->xfer(d->bus->ctx, d->addr, w, wn, r, rn, d->timeout_ms);
    if (err == GIII_OK) {
        d->consecutive_failures = 0;
        return GIII_OK;
    }
    d->errors++;
    if (err == GIII_ERR_TIMEOUT && d->bus->recover != NULL) {
        /* A timeout usually means SDA held low: free the bus for everyone else. */
        d->bus->recover(d->bus->ctx);
        d->bus->recoveries++;
    }
    if (++d->consecutive_failures >= d->max_failures && d->status == GIII_DEV_OK) {
        d->status = GIII_DEV_FAILED;
    }
    return err;
}

giii_err_t giii_i2c_read(giii_i2c_dev_t *d, uint8_t reg, uint8_t *buf, size_t n)
{
    return giii_i2c_xfer(d, &reg, 1, buf, n);
}

giii_err_t giii_i2c_read8(giii_i2c_dev_t *d, uint8_t reg, uint8_t *v)
{
    return giii_i2c_read(d, reg, v, 1);
}

giii_err_t giii_i2c_write8(giii_i2c_dev_t *d, uint8_t reg, uint8_t v)
{
    uint8_t b[2] = {reg, v};
    return giii_i2c_xfer(d, b, 2, NULL, 0);
}

giii_err_t giii_i2c_write(giii_i2c_dev_t *d, uint8_t reg, const uint8_t *buf, size_t n)
{
    uint8_t b[33];
    if (n > 32) {
        return GIII_ERR_INVALID_ARG;
    }
    b[0] = reg;
    memcpy(b + 1, buf, n);
    return giii_i2c_xfer(d, b, n + 1, NULL, 0);
}

giii_err_t giii_i2c_update8(giii_i2c_dev_t *d, uint8_t reg, uint8_t mask, uint8_t value)
{
    uint8_t v;
    giii_err_t err = giii_i2c_read8(d, reg, &v);
    if (err != GIII_OK) {
        return err;
    }
    uint8_t nv = (uint8_t)((v & ~mask) | (value & mask));
    return nv == v ? GIII_OK : giii_i2c_write8(d, reg, nv);
}

giii_dev_status_t giii_i2c_probe(giii_i2c_dev_t *d, int id_reg, uint8_t id_value)
{
    d->status = GIII_DEV_UNPROBED;
    d->consecutive_failures = 0;
    giii_err_t err;
    if (id_reg >= 0) {
        uint8_t v = 0;
        err = d->bus->xfer(d->bus->ctx, d->addr, (const uint8_t[]){(uint8_t)id_reg}, 1, &v, 1,
                           d->timeout_ms);
        if (err == GIII_OK) {
            d->status = v == id_value ? GIII_DEV_OK : GIII_DEV_WRONG_ID;
            return (giii_dev_status_t)d->status;
        }
    } else {
        err = d->bus->xfer(d->bus->ctx, d->addr, NULL, 0, NULL, 0, d->timeout_ms);
        if (err == GIII_OK) {
            d->status = GIII_DEV_OK;
            return GIII_DEV_OK;
        }
    }
    if (err == GIII_ERR_TIMEOUT && d->bus->recover != NULL) {
        d->bus->recover(d->bus->ctx);
        d->bus->recoveries++;
    }
    d->status = GIII_DEV_ABSENT;
    return GIII_DEV_ABSENT;
}

const char *giii_dev_status_name(giii_dev_status_t s)
{
    switch (s) {
    case GIII_DEV_UNPROBED:
        return "unprobed";
    case GIII_DEV_OK:
        return "ok";
    case GIII_DEV_ABSENT:
        return "absent";
    case GIII_DEV_FAILED:
        return "failed";
    case GIII_DEV_WRONG_ID:
        return "wrong-id";
    case GIII_DEV_INDIRECT:
        return "indirect";
    }
    return "?";
}
