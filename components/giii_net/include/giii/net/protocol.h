/* Experimental HTTP/1.1 and RFC6455 helpers over owned giii_net TLS handles.
 * No socket or heap ownership is introduced: revoke/exit remains broker-owned.
 * Feed complete bounded headers/frames; AGAIN means retain bytes and read more. */
#pragma once
#include "giii/net/net.h"
#ifdef __cplusplus
extern "C" {
#endif
#define GIII_HTTP_HEADER_MAX 2048
#define GIII_WS_PAYLOAD_MAX 4096
/* Largest reassembled WebSocket message; it lives in the protocol rx buffer. */
#define GIII_WS_MESSAGE_MAX GIII_WS_PAYLOAD_MAX
/* Trailer section (after the last chunk) and one chunk-size line are bounded. */
#define GIII_HTTP_TRAILER_MAX 2048
#define GIII_HTTP_CHUNK_LINE_MAX 256
/* giii_http_response length for "Transfer-Encoding: chunked"; decode the body
 * with giii_http_chunk_decode. UINT64_MAX still means "until connection close". */
#define GIII_HTTP_LENGTH_CHUNKED (UINT64_MAX - 1)
/* path is origin-form; CR/LF and whitespace injection are rejected. */
int32_t giii_http_get_request(const char *host, const char *path, void *out, size_t cap);
/* Parses the response header, returning consumed bytes. Body stays in caller buffer.
 * Content-Length, chunked and connection-close are supported. Other transfer codings,
 * repeated Transfer-Encoding and Transfer-Encoding with Content-Length are rejected. */
int32_t giii_http_response(const void *data, size_t len, uint16_t *status, uint64_t *length);
/* Incremental chunked-body decoder: feed any slice boundaries, including one byte at
 * a time. Chunk extensions are skipped, trailers are validated and discarded. */
typedef struct {
    uint8_t state, digits;
    uint32_t bytes;
    uint64_t left;
} giii_http_chunk_t;
/* Decodes body bytes from in into out. *used is the input consumed; returns body bytes
 * written (>= 0) or CORRUPT (malformed framing) / OVERFLOW (size or trailer too large).
 * Stops when out is full or input is exhausted. giii_http_chunk_done() is true once the
 * terminating CRLF after the trailers was consumed; remaining input is not touched. */
int32_t giii_http_chunk_decode(giii_http_chunk_t *c, const void *in, size_t in_len, size_t *used,
                               void *out, size_t out_cap);
bool giii_http_chunk_done(const giii_http_chunk_t *c);

/* key is a base64-encoded fresh 16-byte nonce; expected_accept is base64 SHA1(key+GUID).
 * Caller supplies entropy/crypto, so tests can use deterministic vectors. */
int32_t giii_ws_upgrade_request(const char *host, const char *path, const char *key, void *out,
                                size_t cap);
int32_t giii_ws_upgrade_response(const void *data, size_t len, const char *expected_accept);
/* Client frames are always masked. mask must come from a fresh random source per frame.
 * Complete messages only (FIN=1); text/binary/close/ping/pong supported. */
int32_t giii_ws_encode(uint8_t opcode, const uint8_t mask[4], const void *data, size_t len,
                       void *out, size_t cap);
/* Server frames must be unmasked. Returns bytes consumed; payload points into data.
 * Complete messages only: a fragment (FIN=0) is UNSUPPORTED here. */
int32_t giii_ws_decode(const void *data, size_t len, uint8_t *opcode, const uint8_t **payload,
                       size_t *payload_len);
/* Single-frame decoder for fragmented messages: also accepts FIN=0 and opcode 0
 * (continuation). Control frames with FIN=0 are CORRUPT. Message-level rules
 * (continuation without a start, data frame mid-message, size) are up to the caller;
 * giii_protocol_recv enforces them. */
int32_t giii_ws_decode_frame(const void *data, size_t len, bool *fin, uint8_t *opcode,
                             const uint8_t **payload, size_t *payload_len);
/* Nonblocking transport. Tick after giii_net_tick; all buffers are bounded.
 * HTTP bodies are streamed by recv (chunked is decoded); WebSocket recv returns one
 * complete message: fragments are reassembled (up to GIII_WS_MESSAGE_MAX, else OVERFLOW
 * and the protocol FAILS) and control frames between fragments are returned as they
 * arrive. A continuation without a start, or a new data frame mid-message, is CORRUPT.
 * timeout covers request+response, not just the TCP/TLS handshake. */
typedef enum { GIII_PROTOCOL_HTTP = 1, GIII_PROTOCOL_WS = 2 } giii_protocol_kind_t;
typedef enum {
    GIII_PROTOCOL_CONNECTING,
    GIII_PROTOCOL_HEADERS,
    GIII_PROTOCOL_READY,
    GIII_PROTOCOL_DONE,
    GIII_PROTOCOL_FAILED
} giii_protocol_state_t;
typedef struct {
    giii_net_t *net;
    giii_owner_t owner;
    uint16_t socket, status;
    uint8_t kind, state;
    giii_err_t err;
    int64_t deadline_us;
    uint64_t remaining;
    size_t tx_len, tx_pos, rx_len;
    /* WS: rx[0..msg_len) holds the partial message (opcode msg_op), raw frames follow. */
    size_t msg_len;
    uint8_t msg_op;
    giii_http_chunk_t chunk;
    char accept[29];
    uint8_t tx[GIII_WS_PAYLOAD_MAX + 8];
    uint8_t rx[GIII_HTTP_HEADER_MAX + GIII_WS_PAYLOAD_MAX + 8];
} giii_protocol_t;
/* Builds base64 nonce and RFC6455 accept from exactly 16 random bytes. */
giii_err_t giii_ws_nonce(const uint8_t nonce[16], char key[25], char accept[29]);
giii_err_t giii_protocol_open(giii_protocol_t *p, giii_net_t *net, giii_owner_t owner, uint8_t kind,
                              const char *host, uint16_t port, const char *path,
                              const uint8_t nonce[16], int64_t now_us, uint32_t timeout_ms);
void giii_protocol_tick(giii_protocol_t *p, int64_t now_us);
/* DONE still permits draining buffered frames after EOF. WS EOF with no frame
 * returns 0/opcode=0; an empty close frame returns 0/opcode=8. Truncated final
 * frames return CORRUPT after preceding complete frames have been delivered. */
int32_t giii_protocol_recv(giii_protocol_t *p, void *out, size_t cap, uint8_t *opcode);
/* WS frames only; returns AGAIN while a previous queued frame drains. */
giii_err_t giii_protocol_send(giii_protocol_t *p, uint8_t opcode, const uint8_t mask[4],
                              const void *data, size_t len);
void giii_protocol_close(giii_protocol_t *p);

#ifdef __cplusplus
}
#endif
