/*
 * BLE-MIDI packet codec (#17, "MIDI over Bluetooth LE" 1.0). The GATT part
 * (service 03B80E5A-EDE8-4B33-A751-6CE34EC4C700, one notify/write
 * characteristic) uses the generic broker; this file only turns MIDI
 * messages into packets and back, with 13-bit millisecond timestamps,
 * running status and SysEx split across packets.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_BLEMIDI_MAX_PACKET 512
#define GIII_BLEMIDI_SYSEX_MAX 256

extern const uint8_t giii_blemidi_service_uuid[16];
extern const uint8_t giii_blemidi_char_uuid[16];

typedef struct {
    uint8_t buf[GIII_BLEMIDI_MAX_PACKET];
    uint16_t len;
    uint16_t cap; /* ATT MTU - 3 */
    uint8_t ts_high;
} giii_blemidi_enc_t;

void giii_blemidi_enc_init(giii_blemidi_enc_t *e, uint16_t mtu);
/*
 * Appends one complete MIDI message (channel, system common, real-time or a
 * SysEx that fits). GIII_ERR_OVERFLOW: flush the packet and add again.
 * GIII_ERR_INVALID_ARG: not a well-formed message.
 */
giii_err_t giii_blemidi_add(giii_blemidi_enc_t *e, uint16_t ts_ms, const uint8_t *msg, size_t len);
/* The finished packet (len 0 when nothing was added); resets the encoder. */
uint16_t giii_blemidi_take(giii_blemidi_enc_t *e, uint8_t *out, uint16_t cap);

typedef void (*giii_blemidi_cb)(void *ctx, uint16_t ts_ms, const uint8_t *msg, size_t len);

typedef struct {
    uint8_t running; /* running status */
    bool in_sysex;
    uint16_t sysex_len;
    bool sysex_overflow;
    uint16_t sysex_ts;
    uint8_t sysex[GIII_BLEMIDI_SYSEX_MAX];
    uint32_t malformed;
} giii_blemidi_dec_t;

void giii_blemidi_dec_init(giii_blemidi_dec_t *d);
/* Decodes one packet. Malformed packets are counted and stop at the bad byte. */
giii_err_t giii_blemidi_decode(giii_blemidi_dec_t *d, const uint8_t *p, size_t len,
                               giii_blemidi_cb cb, void *ctx);

#ifdef __cplusplus
}
#endif
