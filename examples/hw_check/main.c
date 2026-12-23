/*
 * giii_hw_check <dir | hardware.json> [--hardware-test] [--driver <id>]...
 *
 * Runs the device's own checks on a hardware profile (#26) against the CoreS3 Lite connectors,
 * so `giii hw lint` refuses on the PC exactly what the device would refuse. --driver names a
 * driver package that counts as installed (without any, drivers are not checked).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/bus.h"

static const char *s_drivers[16];
static int s_ndrivers;

static bool installed(void *ctx, const char *id)
{
    (void)ctx;
    for (int i = 0; i < s_ndrivers; i++) {
        if (strcmp(s_drivers[i], id) == 0) {
            return true;
        }
    }
    return false;
}

int main(int argc, char **argv)
{
    const char *path = NULL;
    bool hw_test = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--hardware-test") == 0) {
            hw_test = true;
        } else if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc && s_ndrivers < 16) {
            s_drivers[s_ndrivers++] = argv[++i];
        } else {
            path = argv[i];
        }
    }
    if (path == NULL) {
        (void)fprintf(stderr, "usage: giii_hw_check <dir | hardware.json> [--hardware-test]\n");
        return 2;
    }
    char file[1024];
    size_t pl = strlen(path);
    (void)snprintf(file, sizeof(file), "%s%s", path,
                   pl > 5 && strcmp(path + pl - 5, ".json") == 0 ? "" : "/hardware.json");
    FILE *f = fopen(file, "rb");
    if (f == NULL) {
        (void)printf("error: %s: cannot open\n", file);
        return 1;
    }
    static char json[8193];
    size_t n = fread(json, 1, sizeof(json), f);
    (void)fclose(f);
    static giii_bus_t bus;
    static const giii_bus_ops_t ops = {0};
    uint8_t np;
    const giii_bus_port_t *ports = giii_bus_ports_cores3(hw_test, &np);
    giii_bus_init(&bus, &ops, ports, np, 500);
    static giii_hw_profile_t p;
    char why[200] = "";
    giii_err_t e =
        giii_hw_parse(&bus, json, n, s_ndrivers > 0 ? installed : NULL, NULL, &p, why, sizeof(why));
    if (e != GIII_OK) {
        (void)printf("error: %s\n", why);
        return 1;
    }
    static const char *const fns[] = {"-", "i2c", "gpio", "uart"};
    for (uint8_t i = 0; i < np; i++) {
        if (p.use[i] != 0) {
            (void)printf("ok: %s: %s%s\n", ports[i].name, fns[p.use[i]], p.power[i] ? ", 5 V" : "");
        }
    }
    for (uint8_t i = 0; i < p.ndev; i++) {
        (void)printf("ok: Port %s 0x%02x %s %s\n", ports[p.dev[i].port].id, p.dev[i].addr,
                     p.dev[i].name, p.dev[i].driver);
    }
    for (uint8_t i = 0; i < p.nin; i++) {
        (void)printf("ok: Port %s pin %u: %s\n", ports[p.in[i].port].id, p.in[i].pin,
                     p.in[i].kind == GIII_HWIN_ENCODER ? "encoder" : "button");
    }
    (void)printf("ok: 5 V for devices: %u of 500 mA (design value)\n", (unsigned)p.total_ma);
    return 0;
}
