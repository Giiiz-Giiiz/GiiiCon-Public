/*
 * libFuzzer target: HID report descriptor + reports from an untrusted device.
 * Input layout: [desc_len:1][descriptor][report bytes...], reports are fed in
 * 8-byte chunks through the adapter into a router.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "giii/input/adapters.h"

static void sink(void *ctx, giii_owner_t to, const giii_input_event_t *ev)
{
    (void)ctx;
    (void)to;
    (void)ev;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1) {
        return 0;
    }
    size_t dlen = data[0];
    if (dlen > size - 1) {
        dlen = size - 1;
    }
    static giii_input_router_t r;
    giii_input_config_t cfg = {.deliver = sink};
    giii_input_init(&r, &cfg);
    giii_input_set_focus(&r, 1, "fuzz");
    static giii_hid_input_t h;
    char why[96];
    if (giii_hid_input_open(&h, &r, GIII_DEV_USB_HID, "fuzz", 0, 0, data + 1, dlen, why,
                            sizeof(why)) != GIII_OK) {
        return 0;
    }
    const uint8_t *rep = data + 1 + dlen;
    size_t left = size - 1 - dlen;
    int64_t t = 0;
    while (left > 0) {
        size_t n = left < 8 ? left : 8;
        (void)giii_hid_input_report(&h, rep, n, t += 1000);
        giii_input_tick(&r, t);
        rep += n;
        left -= n;
    }
    giii_hid_input_close(&h);
    for (int i = 0; i < GIII_INPUT_MAX_HELD; i++) {
        if (r.held[i].used) {
            __builtin_trap(); /* a disconnect must leave nothing held */
        }
    }
    return 0;
}
