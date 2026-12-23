/* ESP-IDF i2c_master backend. The HAL is the only user of the controller. */
#include <string.h>

#include "driver/i2c_master.h"
#include "giii/hal/i2c.h"

#define MAX_DEVS 16

typedef struct {
    i2c_master_bus_handle_t bus;
    uint32_t hz;
    struct {
        uint8_t addr;
        i2c_master_dev_handle_t handle;
    } devs[MAX_DEVS];
    int ndevs;
} esp_bus_t;

static esp_bus_t s_buses[2];

static giii_err_t map(esp_err_t e)
{
    switch (e) {
    case ESP_OK:
        return GIII_OK;
    case ESP_ERR_TIMEOUT:
        return GIII_ERR_TIMEOUT;
    case ESP_ERR_NOT_FOUND:
    case ESP_FAIL: /* NACK */
        return GIII_ERR_NOT_FOUND;
    case ESP_ERR_INVALID_STATE:
        return GIII_ERR_STATE;
    default:
        return GIII_ERR_IO;
    }
}

static i2c_master_dev_handle_t dev_for(esp_bus_t *b, uint8_t addr)
{
    for (int i = 0; i < b->ndevs; i++) {
        if (b->devs[i].addr == addr) {
            return b->devs[i].handle;
        }
    }
    if (b->ndevs >= MAX_DEVS) {
        return NULL;
    }
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = b->hz,
    };
    i2c_master_dev_handle_t h;
    if (i2c_master_bus_add_device(b->bus, &cfg, &h) != ESP_OK) {
        return NULL;
    }
    b->devs[b->ndevs].addr = addr;
    b->devs[b->ndevs++].handle = h;
    return h;
}

static giii_err_t esp_xfer(void *ctx, uint8_t addr, const uint8_t *w, size_t wn, uint8_t *r,
                           size_t rn, uint32_t timeout_ms)
{
    esp_bus_t *b = ctx;
    if (wn == 0 && rn == 0) {
        return map(i2c_master_probe(b->bus, addr, (int)timeout_ms));
    }
    i2c_master_dev_handle_t h = dev_for(b, addr);
    if (h == NULL) {
        return GIII_ERR_NO_MEM;
    }
    if (rn == 0) {
        return map(i2c_master_transmit(h, w, wn, (int)timeout_ms));
    }
    if (wn == 0) {
        return map(i2c_master_receive(h, r, rn, (int)timeout_ms));
    }
    return map(i2c_master_transmit_receive(h, w, wn, r, rn, (int)timeout_ms));
}

static giii_err_t esp_recover(void *ctx)
{
    esp_bus_t *b = ctx;
    return map(i2c_master_bus_reset(b->bus));
}

giii_err_t giii_i2c_esp_open(giii_i2c_bus_t *bus, int port, int sda, int scl, uint32_t hz,
                             const char *name)
{
    if (port < 0 || port > 1) {
        return GIII_ERR_INVALID_ARG;
    }
    esp_bus_t *b = &s_buses[port];
    memset(b, 0, sizeof(*b));
    i2c_master_bus_config_t cfg = {
        .i2c_port = port,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    giii_err_t err = map(i2c_new_master_bus(&cfg, &b->bus));
    if (err != GIII_OK) {
        return err;
    }
    b->hz = hz;
    memset(bus, 0, sizeof(*bus));
    bus->ctx = b;
    bus->name = name;
    bus->xfer = esp_xfer;
    bus->recover = esp_recover;
    return GIII_OK;
}
