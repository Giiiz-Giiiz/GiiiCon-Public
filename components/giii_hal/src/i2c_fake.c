#include <string.h>

#include "giii/hal/i2c.h"

giii_i2c_fake_dev_t *giii_i2c_fake_get(giii_i2c_fake_t *f, uint8_t addr)
{
    for (int i = 0; i < 16; i++) {
        if (f->devs[i].present && f->devs[i].addr == addr) {
            return &f->devs[i];
        }
    }
    return NULL;
}

static giii_err_t fake_xfer(void *ctx, uint8_t addr, const uint8_t *w, size_t wn, uint8_t *r,
                            size_t rn, uint32_t timeout_ms)
{
    (void)timeout_ms;
    giii_i2c_fake_t *f = ctx;
    f->xfers++;
    for (int i = 0; i < 16; i++) {
        if (f->devs[i].present && f->devs[i].stuck) {
            return GIII_ERR_TIMEOUT; /* one stuck slave blocks the whole bus */
        }
    }
    giii_i2c_fake_dev_t *d = giii_i2c_fake_get(f, addr);
    if (d == NULL || d->nack) {
        return GIII_ERR_NOT_FOUND;
    }
    if (wn > 0) {
        d->ptr = w[0];
        for (size_t k = 1; k < wn; k++) {
            uint8_t reg = d->ptr++;
            d->regs[reg] = w[k];
            d->writes[reg]++;
            if (d->on_write != NULL) {
                d->on_write(d, reg, w[k], d->ctx);
            }
        }
    }
    for (size_t k = 0; k < rn; k++) {
        uint8_t reg = d->ptr++;
        if (d->on_read != NULL) {
            d->on_read(d, reg, d->ctx);
        }
        r[k] = d->regs[reg];
    }
    return GIII_OK;
}

static giii_err_t fake_recover(void *ctx)
{
    giii_i2c_fake_t *f = ctx;
    f->recovers++;
    if (f->recover_fixes_stuck) {
        for (int i = 0; i < 16; i++) {
            f->devs[i].stuck = false;
        }
    }
    return GIII_OK;
}

void giii_i2c_fake_init(giii_i2c_fake_t *f, giii_i2c_bus_t *bus)
{
    memset(f, 0, sizeof(*f));
    f->recover_fixes_stuck = true;
    memset(bus, 0, sizeof(*bus));
    bus->ctx = f;
    bus->name = "fake";
    bus->xfer = fake_xfer;
    bus->recover = fake_recover;
}

giii_i2c_fake_dev_t *giii_i2c_fake_add(giii_i2c_fake_t *f, uint8_t addr)
{
    for (int i = 0; i < 16; i++) {
        if (!f->devs[i].present) {
            memset(&f->devs[i], 0, sizeof(f->devs[i]));
            f->devs[i].present = true;
            f->devs[i].addr = addr;
            return &f->devs[i];
        }
    }
    return NULL;
}
