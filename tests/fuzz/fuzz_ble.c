/*
 * libFuzzer target: over-the-air BLE data — advertising reports into the scan
 * broker and BLE-MIDI packets into the decoder (both come from any nearby device).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "giii/net/ble.h"
#include "giii/net/blemidi.h"
#include "giii/net/protocol.h"

static void midi_cb(void *ctx, uint16_t ts, const uint8_t *msg, size_t len)
{
    (void)ctx;
    (void)ts;
    if (len == 0 || len > GIII_BLEMIDI_SYSEX_MAX || (msg[0] & 0x80) == 0) {
        __builtin_trap(); /* every delivered message starts with a status byte */
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0) {
        return 0;
    }
    uint16_t status;
    uint64_t length;
    (void)giii_http_response(data, size, &status, &length);
    (void)giii_ws_upgrade_response(data, size, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    uint8_t opcode;
    const uint8_t *payload;
    size_t payload_len;
    int32_t consumed = giii_ws_decode(data, size, &opcode, &payload, &payload_len);
    if (consumed > 0 && ((size_t)consumed > size || payload < data || payload_len > size ||
                         payload > data + size - payload_len)) {
        __builtin_trap();
    }
    bool fin;
    consumed = giii_ws_decode_frame(data, size, &fin, &opcode, &payload, &payload_len);
    if (consumed > 0 && ((size_t)consumed > size || payload < data || payload_len > size ||
                         payload > data + size - payload_len)) {
        __builtin_trap();
    }
    /* chunked body: first byte picks the output size, input fed in uneven slices */
    giii_http_chunk_t chunk = {0};
    uint8_t out[16];
    size_t out_cap = 1 + (data[0] & 15), total = 0;
    for (size_t at = 1, step = 1; at < size && !giii_http_chunk_done(&chunk); step = step % 7 + 1) {
        size_t take = size - at < step ? size - at : step, used = 0;
        int32_t w = giii_http_chunk_decode(&chunk, data + at, take, &used, out, out_cap);
        if (w < 0) {
            break;
        }
        total += (size_t)w;
        if (w > (int32_t)out_cap || used > take || total > size) {
            __builtin_trap();
        }
        at += used;
        if (used == 0 && w == 0) {
            break;
        }
    }
    giii_ble_adv_fields_t f;
    uint8_t n = (uint8_t)(size > 31 ? 31 : size);
    (void)giii_ble_adv_parse(data, n, &f);
    if (memchr(f.name, '\0', sizeof(f.name)) == NULL) {
        __builtin_trap();
    }
    static giii_blemidi_dec_t d;
    giii_blemidi_dec_init(&d);
    /* split the input into packets at every 0xFF byte to exercise SysEx continuation */
    size_t start = 0;
    for (size_t i = 0; i <= size; i++) {
        if (i == size || data[i] == 0xFF) {
            if (i > start) {
                (void)giii_blemidi_decode(&d, data + start, i - start, midi_cb, NULL);
            }
            start = i + 1;
        }
    }
    return 0;
}
