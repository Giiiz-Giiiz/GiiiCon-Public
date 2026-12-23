/*
 * libFuzzer target: hardware.json (#26). What the checker accepts uses only connectors and pins
 * this board has, never a reserved pin, never 5 V logic on 3.3 V pins, never HOME.
 */
#include <stddef.h>
#include <stdint.h>

#include "giii/bus.h"
#include "giii/input/input.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static giii_bus_t bus;
    static giii_hw_profile_t p;
    static const giii_bus_ops_t ops = {0};
    uint8_t n;
    const giii_bus_port_t *ports = giii_bus_ports_cores3(size > 0 && (data[0] & 1), &n);
    giii_bus_init(&bus, &ops, ports, n, 500);
    char why[200];
    if (giii_hw_parse(&bus, (const char *)data, size, NULL, NULL, &p, why, sizeof(why)) !=
        GIII_OK) {
        return 0;
    }
    uint16_t ma = 0;
    for (uint8_t i = 0; i < p.ndev; i++) {
        if (p.dev[i].port >= n || p.dev[i].addr < 0x08 || p.dev[i].addr > 0x77 ||
            p.dev[i].logic_mv > ports[p.dev[i].port].logic_mv + 300U ||
            p.use[p.dev[i].port] != GIII_BUSFN_I2C) {
            __builtin_trap();
        }
        ma = (uint16_t)(ma + (p.power[p.dev[i].port] ? p.dev[i].ma : 0));
    }
    for (uint8_t i = 0; i < p.nin; i++) {
        const giii_hw_input_t *in = &p.in[i];
        if (in->port >= n || in->pin < 1 || in->pin > GIII_BUS_PINS ||
            (ports[in->port].reserved & (1u << (in->pin - 1))) || in->code == GIII_BTN_HOME ||
            in->code == 0) {
            __builtin_trap();
        }
    }
    if (ma > 500 || p.ndev > GIII_HW_DEVICES || p.nin > GIII_HW_INPUTS) {
        __builtin_trap();
    }
    return 0;
}
