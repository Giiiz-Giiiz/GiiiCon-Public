/*
 * GiiiCon USB management protocol, framing layer (#20).
 *
 * Every byte the companion and the device exchange over the CDC channel is
 * inside a frame, so management traffic, transfer data and logs never share
 * an unstructured stream. Anything outside a frame (boot ROM text, a stray
 * printf) is "noise": counted and handed to a callback, never interpreted.
 *
 *   off size
 *   0   2    SOF 0xA5 0x47
 *   2   1    framing version (1)
 *   3   1    kind (REQ / RESP / EVT / DATA)
 *   4   2    request id (LE)
 *   6   2    command (LE)
 *   8   2    payload length (LE), at most the negotiated maximum
 *   10  2    CRC-16/CCITT-FALSE of bytes 0..9
 *   12  len  payload
 *   ..  4    CRC-32 (IEEE) of the payload (LE)
 *
 * The header CRC lets the decoder reject a false start (log text that happens
 * to contain the SOF) before it waits for a payload; on any error it resumes
 * scanning one byte after the false SOF, so a real frame right behind garbage
 * is not lost.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_USBP_SOF0 0xA5
#define GIII_USBP_SOF1 0x47
#define GIII_USBP_FRAMING 1
#define GIII_USBP_HDR 12
#define GIII_USBP_TRAILER 4
#define GIII_USBP_MAX_PAYLOAD 4096 /* hard cap; HELLO may lower it */
#define GIII_USBP_MIN_PAYLOAD 512
#define GIII_USBP_FRAME_MAX (GIII_USBP_HDR + GIII_USBP_MAX_PAYLOAD + GIII_USBP_TRAILER)

typedef enum {
    GIII_USBP_REQ = 1,  /* companion -> device */
    GIII_USBP_RESP = 2, /* device -> companion, final answer to a request id */
    GIII_USBP_EVT = 3,  /* device -> companion, unsolicited (log, pending, state) */
    GIII_USBP_DATA = 4, /* transfer chunk, either direction: u32 offset + bytes */
} giii_usbp_kind_t;

typedef struct {
    uint8_t kind;
    uint16_t id;
    uint16_t cmd;
    uint16_t len;
    const uint8_t *payload; /* valid only during the callback */
} giii_usbp_frame_t;

uint16_t giii_usbp_crc16(const uint8_t *p, size_t n);
uint32_t giii_usbp_crc32(const uint8_t *p, size_t n);

/* Encodes one frame; returns its size, 0 if it does not fit or len is over the hard cap. */
size_t giii_usbp_encode(uint8_t *out, size_t cap, uint8_t kind, uint16_t id, uint16_t cmd,
                        const void *payload, size_t len);

typedef void (*giii_usbp_frame_fn)(void *ctx, const giii_usbp_frame_t *f);
typedef void (*giii_usbp_noise_fn)(void *ctx, const uint8_t *p, size_t n);

typedef struct {
    uint8_t buf[GIII_USBP_FRAME_MAX];
    size_t have;
    uint16_t max_payload;
    giii_usbp_frame_fn on_frame;
    giii_usbp_noise_fn on_noise;
    void *ctx;
    /* stats */
    uint32_t frames, noise_bytes, bad_header, bad_crc, too_long;
} giii_usbp_dec_t;

void giii_usbp_dec_init(giii_usbp_dec_t *d, uint16_t max_payload, giii_usbp_frame_fn on_frame,
                        giii_usbp_noise_fn on_noise, void *ctx);
/* Frames longer than this are rejected (as noise) from now on. */
void giii_usbp_dec_set_max(giii_usbp_dec_t *d, uint16_t max_payload);
void giii_usbp_dec_feed(giii_usbp_dec_t *d, const uint8_t *data, size_t len);
/* Drops a partial frame (link reset, timeout); the bytes count as noise. */
void giii_usbp_dec_reset(giii_usbp_dec_t *d);

/* Little-endian helpers shared with the server. */
static inline void giii_usbp_put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static inline void giii_usbp_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static inline uint16_t giii_usbp_get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}
static inline uint32_t giii_usbp_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

#ifdef __cplusplus
}
#endif
