/*
 * libFuzzer target: USB configuration descriptors (#21) as a class provider or a device would
 * hand them over, and USB-MIDI packets from an external device. What the checker accepts fits
 * the controller; nothing reads outside the input.
 */
#include <stddef.h>
#include <stdint.h>

#include "giii/usb/otg.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    giii_usb_caps_t caps;
    giii_usb_caps_esp32s3(&caps);
    giii_usb_plan_t p;
    char why[160];
    if (giii_usb_desc_check(data, size, &caps, &p, why, sizeof(why)) == GIII_OK) {
        unsigned eps = 0, in = 0;
        for (uint8_t i = 0; i < p.n; i++) {
            eps += p.f[i].ep_in + p.f[i].ep_out;
            in += p.f[i].ep_in;
        }
        if (eps > caps.max_eps || in > caps.max_in || p.n > GIII_USB_PLAN_MAX) {
            __builtin_trap();
        }
    }
    for (size_t i = 0; i + 4 <= size; i += 4) {
        giii_midi_msg_t m;
        if (giii_midi_unpack(data + i, &m)) {
            uint8_t back[4];
            uint8_t msg[3] = {m.status, m.data[0], m.data[1]};
            if (m.len < 1 || m.len > 3 || giii_midi_pack(m.cable, msg, m.len, back) != GIII_OK ||
                back[1] != m.status) {
                __builtin_trap(); /* what we accept from a device we could send ourselves */
            }
        }
    }
    return 0;
}
