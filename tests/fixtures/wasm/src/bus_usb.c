#include "giii_wasm.h"

_Static_assert(sizeof(giii_bus_request_t) == 32, "bus wire layout");
_Static_assert(sizeof(giii_device_t) == 96, "device wire layout");
static giii_bus_request_t req = {.port = "A", .fn = 1, .naddr = 1, .addrs = {0x23}};
static int32_t lease;

int32_t giii_start(void)
{
    /* Without permission even a valid port request is refused. */
    if (giii_bus_open(&req) != -5)
        return 1;
    char mode[16];
    giii_device_t device;
    if (giii_usb_mode(mode, sizeof(mode)) != 10 || mode[0] != 'c')
        return 2;
    if (giii_device_read(0, &device) != 0 || device.feature[0] != 's')
        return 3;
    if (giii_device_read(24, &device) >= 0)
        return 4;
    giii_log(1, "bus permission ok");
    return 0;
}

int32_t giii_event(int32_t kind, int32_t a, int32_t b, int32_t h, int64_t t)
{
    (void)b;
    (void)h;
    (void)t;
    if (kind == 128) {
        if (a == 1)
            return giii_bus_open((void *)0xfffffff0u);
        if (a == 2)
            return giii_usb_send(1, (void *)0xfffffff0u, 7);
        lease = giii_bus_open(&req);
        uint8_t w = 1, r[2];
        if (lease < 0 || giii_bus_i2c(lease, 0x23, &w, 1, r, 2) != 2 || r[0] != 42)
            return 5;
        if (giii_bus_i2c(lease, 0x24, &w, 1, r, 2) >= 0)
            return 6;
        if (giii_bus_i2c(lease, 0x23, &w, 65, r, 2) >= 0)
            return 7;
        if (giii_usb_open(1) != 0)
            return 8;
        uint8_t pad[7] = {0, 0, 255, 0, 0, 0, 0};
        uint8_t keys[8] = {0};
        uint8_t midi[4] = {9, 0x90, 60, 100};
        if (giii_usb_send(1, pad, 7) != 0 || giii_usb_send(2, keys, 8) != 0 ||
            giii_usb_send(3, midi, 4) != 0 || giii_usb_send(1, pad, 6) >= 0)
            return 9;
        giii_log(1, "bus usb ok");
    }
    if (kind == 129) {
        if (giii_bus_close(lease) != 0 || giii_bus_close(lease) >= 0)
            return 10;
        if (giii_usb_close() != 0)
            return 11;
        giii_log(1, "stale bus ok");
    }
    return 0;
}
