#include "giii/net/protocol.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii_test.h"
#include <stdlib.h>
#include <string.h>

static void test_http(void)
{
    char out[512];
    CHECK(giii_http_get_request("example.com", "/a?b=1", out, sizeof(out)) > 0);
    CHECK_CONTAINS(out, "Host: example.com\r\n");
    CHECK(giii_http_get_request("example.com\r\nBad: x", "/", out, sizeof(out)) ==
          GIII_ERR_INVALID_ARG);
    CHECK(giii_http_get_request("example.com", "/\r\n", out, sizeof(out)) == GIII_ERR_INVALID_ARG);
    CHECK(giii_http_get_request("example.com", "/", out, 4) == GIII_ERR_OVERFLOW);
    const char *response = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
    uint16_t status;
    uint64_t n;
    size_t h = strlen(response) - 5;
    for (size_t i = 0; i < h; i++)
        CHECK(giii_http_response(response, i, &status, &n) == GIII_ERR_AGAIN);
    CHECK(giii_http_response(response, strlen(response), &status, &n) == (int32_t)h);
    CHECK(status == 200 && n == 5);
    const char *bad = "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551616\r\n\r\n";
    CHECK(giii_http_response(bad, strlen(bad), &status, &n) == GIII_ERR_CORRUPT);
    bad = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\n";
    CHECK(giii_http_response(bad, strlen(bad), &status, &n) == GIII_ERR_CORRUPT);
    const char *chunked = "HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n";
    CHECK(giii_http_response(chunked, strlen(chunked), &status, &n) == (int32_t)strlen(chunked));
    CHECK(status == 200 && n == GIII_HTTP_LENGTH_CHUNKED);
    bad = "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n";
    CHECK(giii_http_response(bad, strlen(bad), &status, &n) == GIII_ERR_UNSUPPORTED);
    bad = "HTTP/1.1 200 OK\r\nTransfer-Encoding: identity\r\n\r\n";
    CHECK(giii_http_response(bad, strlen(bad), &status, &n) == GIII_ERR_UNSUPPORTED);
    bad = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 5\r\n\r\n";
    CHECK(giii_http_response(bad, strlen(bad), &status, &n) == GIII_ERR_CORRUPT);
    bad = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n\r\n";
    CHECK(giii_http_response(bad, strlen(bad), &status, &n) == GIII_ERR_CORRUPT);
    /* The chunked marker must not be reachable through Content-Length. */
    bad = "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551614\r\n\r\n";
    CHECK(giii_http_response(bad, strlen(bad), &status, &n) == GIII_ERR_CORRUPT);
}
/* Feeds wire to the decoder step input bytes at a time with an out_cap-byte output. */
static int32_t chunk_run(const char *wire, size_t step, size_t out_cap, char *body, size_t *got,
                         bool *done)
{
    giii_http_chunk_t c;
    memset(&c, 0, sizeof(c));
    size_t len = strlen(wire), pos = 0, have = 0;
    char pending[512];
    *got = 0;
    for (int guard = 0; guard < 4096 && !giii_http_chunk_done(&c); guard++) {
        size_t take = len - pos < step ? len - pos : step;
        if (have + take > sizeof(pending))
            return GIII_ERR_OVERFLOW;
        memcpy(pending + have, wire + pos, take);
        pos += take;
        have += take;
        char out[64];
        size_t used = 0;
        int32_t r = giii_http_chunk_decode(&c, pending, have, &used, out,
                                           out_cap < sizeof(out) ? out_cap : sizeof(out));
        if (r < 0)
            return r;
        memcpy(body + *got, out, (size_t)r);
        *got += (size_t)r;
        memmove(pending, pending + used, have - used);
        have -= used;
        if (!take && !used && !r)
            break; /* stalled: input ended mid-body */
    }
    body[*got] = 0;
    *done = giii_http_chunk_done(&c);
    return GIII_OK;
}
static void test_chunked(void)
{
    char body[128];
    size_t got;
    bool done;
    const char *wire = "5\r\nhello\r\n6;name=\"v\";x\r\n world\r\nA ;ext\r\n0123456789\r\n"
                       "00\r\nX-Trailer: a\r\nY: b\r\n\r\n";
    /* Any split of the input and any output size gives the same body. */
    size_t steps[] = {1, 2, 3, 7, 1000}, caps[] = {1, 2, 5, 64};
    for (size_t i = 0; i < 5; i++)
        for (size_t j = 0; j < 4; j++) {
            CHECK(chunk_run(wire, steps[i], caps[j], body, &got, &done) == GIII_OK);
            CHECK(done && got == 21 && strcmp(body, "hello world0123456789") == 0);
        }
    /* Hex sizes: upper/lower case, leading zeros; no trailers. */
    CHECK(chunk_run("0000000003\r\nabc\r\n0\r\n\r\n", 1, 64, body, &got, &done) == GIII_OK);
    CHECK(done && got == 3 && strcmp(body, "abc") == 0);
    CHECK(chunk_run("0\r\n\r\n", 1, 64, body, &got, &done) == GIII_OK && done && got == 0);
    /* Truncated input just stalls; it never reports done. */
    for (size_t cut = 0; cut < strlen(wire); cut++) {
        char part[128];
        memcpy(part, wire, cut);
        part[cut] = 0;
        CHECK(chunk_run(part, 1, 64, body, &got, &done) == GIII_OK && !done);
    }
    /* Bytes after the final CRLF are left alone. */
    giii_http_chunk_t c;
    memset(&c, 0, sizeof(c));
    size_t used;
    char out[8];
    const char *two = "1\r\nz\r\n0\r\n\r\nNEXT";
    CHECK(giii_http_chunk_decode(&c, two, strlen(two), &used, out, sizeof(out)) == 1);
    CHECK(giii_http_chunk_done(&c) && used == strlen(two) - 4 && out[0] == 'z');
    /* Malformed framing. */
    const char *corrupt[] = {"\r\n",
                             "g\r\n",
                             "-1\r\n",
                             "5\n",
                             "5\r\nhelloXX",
                             "5\r\nhello\n\n",
                             "1\r\nz\r\n\r\n",
                             ";ext\r\n",
                             "1;a\x01\r\n",
                             "0\r\n\rX",
                             "0\r\nA: b\r\r\n\r\n"};
    for (size_t i = 0; i < sizeof(corrupt) / sizeof(*corrupt); i++) {
        CHECK(chunk_run(corrupt[i], 1, 64, body, &got, &done) == GIII_ERR_CORRUPT);
        CHECK(chunk_run(corrupt[i], 1000, 64, body, &got, &done) == GIII_ERR_CORRUPT);
    }
    /* A 17th significant hex digit would overflow 64 bits. */
    CHECK(chunk_run("10000000000000000\r\n", 1, 64, body, &got, &done) == GIII_ERR_OVERFLOW);
    CHECK(chunk_run("FFFFFFFFFFFFFFFFF\r\n", 1000, 64, body, &got, &done) == GIII_ERR_OVERFLOW);
    /* Huge but representable size is fine until the data runs out. */
    CHECK(chunk_run("FFFFFFFFFFFFFFFF\r\nabc", 1, 64, body, &got, &done) == GIII_OK);
    CHECK(!done && got == 3);
    /* Bounded lines: extension, leading zeros and trailer section. */
    static char big[GIII_HTTP_TRAILER_MAX + GIII_HTTP_CHUNK_LINE_MAX * 4];
    memset(big, 'a', sizeof(big));
    memcpy(big, "1;", 2);
    big[GIII_HTTP_CHUNK_LINE_MAX + 8] = 0;
    memset(&c, 0, sizeof(c));
    CHECK(giii_http_chunk_decode(&c, big, strlen(big), &used, out, sizeof(out)) ==
          GIII_ERR_CORRUPT);
    memset(big, '0', GIII_HTTP_CHUNK_LINE_MAX + 8);
    big[GIII_HTTP_CHUNK_LINE_MAX + 8] = 0;
    memset(&c, 0, sizeof(c));
    CHECK(giii_http_chunk_decode(&c, big, strlen(big), &used, out, sizeof(out)) ==
          GIII_ERR_CORRUPT);
    memset(big, 'a', sizeof(big));
    memcpy(big, "0\r\n", 4);
    memset(&c, 0, sizeof(c));
    CHECK(giii_http_chunk_decode(&c, big, sizeof(big), &used, out, sizeof(out)) ==
          GIII_ERR_OVERFLOW);
    CHECK(giii_http_chunk_decode(NULL, big, 1, &used, out, 1) == GIII_ERR_INVALID_ARG);
}
static void test_ws(void)
{
    char out[512];
    CHECK(giii_ws_upgrade_request("example.com", "/chat", "dGhlIHNhbXBsZSBub25jZQ==", out,
                                  sizeof(out)) > 0);
    const char *response =
        "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: keep-alive, "
        "Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n";
    CHECK(giii_ws_upgrade_response(response, strlen(response), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") ==
          (int32_t)strlen(response));
    CHECK(giii_ws_upgrade_response(response, strlen(response), "a3pPLMBiTxaQ9kYGzzhZRbK+xOo=") ==
          GIII_ERR_CORRUPT);
    uint8_t wire[5000], payload[256];
    const uint8_t mask[] = {0x37, 0xfa, 0x21, 0x3d};
    CHECK(giii_ws_encode(1, mask, "Hello", 5, wire, sizeof(wire)) == 11);
    const uint8_t expected[] = {0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58};
    CHECK(memcmp(wire, expected, sizeof(expected)) == 0);
    uint8_t op;
    const uint8_t *p;
    size_t n;
    CHECK(giii_ws_decode(wire, 11, &op, &p, &n) == GIII_ERR_CORRUPT);
    memset(payload, 'x', sizeof(payload));
    CHECK(giii_ws_encode(2, mask, payload, sizeof(payload), wire, sizeof(wire)) == 264);
    wire[0] = 0x82;
    wire[1] = 126;
    wire[2] = 1;
    wire[3] = 0;
    memcpy(wire + 4, payload, 256);
    for (size_t i = 0; i < 260; i++)
        CHECK(giii_ws_decode(wire, i, &op, &p, &n) == GIII_ERR_AGAIN);
    CHECK(giii_ws_decode(wire, 260, &op, &p, &n) == 260 && op == 2 && n == 256 && p[0] == 'x');
    wire[0] = 0x02;
    CHECK(giii_ws_decode(wire, 260, &op, &p, &n) == GIII_ERR_UNSUPPORTED);
    CHECK(giii_ws_encode(9, mask, payload, 126, wire, sizeof(wire)) == GIII_ERR_OVERFLOW);
    wire[0] = 0x88;
    wire[1] = 1;
    CHECK(giii_ws_decode(wire, 3, &op, &p, &n) == GIII_ERR_CORRUPT);
}
/* Wire frame: FIN/opcode, unmasked payload (server to client). */
static size_t frame(uint8_t *out, bool fin, uint8_t op, const void *data, size_t len)
{
    size_t h = 2;
    out[0] = (uint8_t)((fin ? 0x80 : 0) | op);
    if (len < 126)
        out[1] = (uint8_t)len;
    else {
        out[1] = 126;
        out[2] = (uint8_t)(len >> 8);
        out[3] = (uint8_t)len;
        h = 4;
    }
    if (len)
        memcpy(out + h, data, len);
    return h + len;
}
static void test_ws_frames(void)
{
    uint8_t wire[300], op;
    bool fin;
    const uint8_t *p;
    size_t n;
    size_t w = frame(wire, false, 1, "Hel", 3);
    CHECK(giii_ws_decode_frame(wire, w, &fin, &op, &p, &n) == (int32_t)w);
    CHECK(!fin && op == 1 && n == 3 && memcmp(p, "Hel", 3) == 0);
    /* The complete-message decoder still refuses fragments and stray continuations. */
    CHECK(giii_ws_decode(wire, w, &op, &p, &n) == GIII_ERR_UNSUPPORTED);
    w = frame(wire, true, 0, "lo", 2);
    CHECK(giii_ws_decode_frame(wire, w, &fin, &op, &p, &n) == (int32_t)w && fin && op == 0);
    CHECK(giii_ws_decode(wire, w, &op, &p, &n) == GIII_ERR_CORRUPT);
    for (size_t i = 0; i < w; i++)
        CHECK(giii_ws_decode_frame(wire, i, &fin, &op, &p, &n) == GIII_ERR_AGAIN);
    /* Control frames must not be fragmented. */
    w = frame(wire, false, 9, "x", 1);
    CHECK(giii_ws_decode_frame(wire, w, &fin, &op, &p, &n) == GIII_ERR_CORRUPT);
    w = frame(wire, false, 8, "", 0);
    CHECK(giii_ws_decode_frame(wire, w, &fin, &op, &p, &n) == GIII_ERR_CORRUPT);
    w = frame(wire, true, 3, "", 0);
    CHECK(giii_ws_decode_frame(wire, w, &fin, &op, &p, &n) == GIII_ERR_CORRUPT);
    CHECK(giii_ws_decode_frame(NULL, 2, &fin, &op, &p, &n) == GIII_ERR_INVALID_ARG);
}
static const char *input;
static size_t input_pos, sent;
static unsigned closed;
static bool eof;
static size_t input_len;
static int fake_open(void *ctx, uint8_t kind, const char *host, uint16_t port)
{
    (void)ctx;
    (void)host;
    (void)port;
    CHECK(kind == GIII_SOCK_TLS);
    return 0;
}
static uint8_t fake_poll(void *ctx, int id, uint32_t *r, uint32_t *w, giii_err_t *err)
{
    (void)ctx;
    (void)id;
    (void)err;
    *r = eof ? (uint32_t)(input_len - input_pos) : 0;
    *w = 5;
    return (uint8_t)(GIII_SOCK_ST_CONNECTED |
                     (eof && input_pos == input_len ? GIII_SOCK_ST_CLOSED : 0));
}
static int32_t fake_send(void *ctx, int id, const void *data, size_t n)
{
    (void)ctx;
    (void)id;
    (void)data;
    if (n > 5)
        n = 5;
    sent += n;
    return (int32_t)n;
}
static int32_t fake_recv(void *ctx, int id, void *out, size_t cap)
{
    (void)ctx;
    (void)id;
    size_t n = (eof ? input_len : strlen(input)) - input_pos;
    if (n > cap)
        n = cap;
    if (n > 3)
        n = 3;
    memcpy(out, input + input_pos, n);
    input_pos += n;
    return (int32_t)n;
}
static void fake_close(void *ctx, int id)
{
    (void)ctx;
    (void)id;
    closed++;
}
static giii_err_t create(void *ctx, giii_app_instance_t *a, void **out)
{
    (void)ctx;
    *out = a;
    return GIII_OK;
}
static giii_err_t deliver(void *ctx, giii_app_instance_t *a, void *state, const giii_event_t *e)
{
    (void)ctx;
    (void)a;
    (void)state;
    (void)e;
    return GIII_OK;
}
typedef struct {
    uint8_t op;
    size_t len;
    char data[GIII_WS_MESSAGE_MAX + 16];
} msg_t;
static const char upgrade_head[] =
    "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
    "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n";
static uint8_t stream[3 * GIII_WS_MESSAGE_MAX];
/* Opens a WS to the fake peer that sends stream[0..len) then EOF. Collects messages
 * with a cap-byte recv buffer, calling recv once per tick, until DONE or an error. */
static size_t run_ws(giii_net_t *net, giii_owner_t owner, giii_protocol_t *p, size_t len,
                     size_t cap, msg_t *out, size_t max, int32_t *err)
{
    static const uint8_t nonce[] = "the sample nonce";
    input = (const char *)stream;
    input_len = len;
    input_pos = 0;
    CHECK(giii_protocol_open(p, net, owner, GIII_PROTOCOL_WS, "example.com", 443, "/chat", nonce, 0,
                             1000) == GIII_OK);
    size_t count = 0;
    *err = 0;
    for (int i = 0; i < 20000 && count < max; i++) {
        giii_net_tick(net, i);
        giii_protocol_tick(p, i);
        if (p->state != GIII_PROTOCOL_READY && p->state != GIII_PROTOCOL_DONE &&
            p->state != GIII_PROTOCOL_FAILED)
            continue;
        uint8_t op = 0;
        int32_t n = giii_protocol_recv(p, out[count].data, cap, &op);
        if (n == GIII_ERR_AGAIN)
            continue;
        if (n < 0) {
            *err = n;
            break;
        }
        if (op == 0)
            break; /* EOF */
        out[count].op = op;
        out[count].len = (size_t)n;
        count++;
    }
    return count;
}
static size_t stream_start(void)
{
    memcpy(stream, upgrade_head, sizeof(upgrade_head) - 1);
    return sizeof(upgrade_head) - 1;
}
static void test_streams(giii_net_t *net, giii_owner_t owner)
{
    static msg_t msgs[8];
    giii_protocol_t *p = malloc(sizeof(*p));
    int32_t err;
    size_t w;
    CHECK(p != NULL);
    eof = true;
    /* Fragmented text with a ping and a pong between fragments, then a plain binary. */
    w = stream_start();
    w += frame(stream + w, false, 1, "Hel", 3);
    w += frame(stream + w, false, 0, "lo, ", 4);
    w += frame(stream + w, true, 9, "pi", 2);
    w += frame(stream + w, false, 0, "", 0);
    w += frame(stream + w, true, 10, "", 0);
    w += frame(stream + w, true, 0, "world", 5);
    w += frame(stream + w, true, 2, "\x01\x02", 2);
    for (size_t cap = 125; cap <= GIII_WS_MESSAGE_MAX; cap += GIII_WS_MESSAGE_MAX - 125) {
        size_t n = run_ws(net, owner, p, w, cap, msgs, 8, &err);
        CHECK(err == 0 && n == 4);
        CHECK(msgs[0].op == 9 && msgs[0].len == 2 && memcmp(msgs[0].data, "pi", 2) == 0);
        CHECK(msgs[1].op == 10 && msgs[1].len == 0);
        CHECK(msgs[2].op == 1 && msgs[2].len == 12 &&
              memcmp(msgs[2].data, "Hello, world", 12) == 0);
        CHECK(msgs[3].op == 2 && msgs[3].len == 2 && msgs[3].data[1] == 2);
        CHECK(p->state == GIII_PROTOCOL_DONE && p->msg_len == 0 && p->msg_op == 0);
    }
    /* Reassembled binary larger than one frame, exactly at the message limit. */
    uint8_t big[GIII_WS_MESSAGE_MAX];
    for (size_t i = 0; i < sizeof(big); i++)
        big[i] = (uint8_t)(i * 7);
    w = stream_start();
    w += frame(stream + w, false, 2, big, 2000);
    w += frame(stream + w, false, 0, big + 2000, 1000);
    w += frame(stream + w, true, 0, big + 3000, sizeof(big) - 3000);
    CHECK(run_ws(net, owner, p, w, GIII_WS_MESSAGE_MAX, msgs, 8, &err) == 1 && err == 0);
    CHECK(msgs[0].op == 2 && msgs[0].len == sizeof(big) &&
          memcmp(msgs[0].data, big, sizeof(big)) == 0);
    /* A buffer that is too small reports OVERFLOW without losing the message. */
    CHECK(run_ws(net, owner, p, w, 100, msgs, 8, &err) == 0 && err == GIII_ERR_OVERFLOW);
    uint8_t op = 0;
    int32_t again = GIII_ERR_OVERFLOW;
    for (int i = 0; i < 20000 && again == GIII_ERR_OVERFLOW; i++) {
        giii_net_tick(net, i + 1000);
        giii_protocol_tick(p, i + 1000);
        again = giii_protocol_recv(p, msgs[0].data, sizeof(msgs[0].data), &op);
    }
    CHECK(again == (int32_t)sizeof(big) && op == 2);
    /* One byte over the limit fails the protocol, as soon as the header says so. */
    w = stream_start();
    w += frame(stream + w, false, 2, big, 2000);
    w += frame(stream + w, false, 0, big, 2000);
    w += frame(stream + w, true, 0, big, 97);
    CHECK(run_ws(net, owner, p, w, GIII_WS_MESSAGE_MAX, msgs, 8, &err) == 0);
    CHECK(err == GIII_ERR_OVERFLOW && p->state == GIII_PROTOCOL_FAILED &&
          p->err == GIII_ERR_OVERFLOW);
    CHECK(giii_protocol_recv(p, msgs[0].data, sizeof(msgs[0].data), &op) == GIII_ERR_OVERFLOW);
    /* Protocol errors: continuation without a start, data frame mid-message. */
    w = stream_start();
    w += frame(stream + w, true, 0, "x", 1);
    CHECK(run_ws(net, owner, p, w, 64, msgs, 8, &err) == 0 && err == GIII_ERR_CORRUPT);
    CHECK(p->state == GIII_PROTOCOL_FAILED);
    w = stream_start();
    w += frame(stream + w, false, 1, "ab", 2);
    w += frame(stream + w, true, 1, "cd", 2);
    CHECK(run_ws(net, owner, p, w, 64, msgs, 8, &err) == 0 && err == GIII_ERR_CORRUPT);
    w = stream_start();
    w += frame(stream + w, false, 1, "ab", 2);
    w += frame(stream + w, false, 2, "cd", 2);
    CHECK(run_ws(net, owner, p, w, 64, msgs, 8, &err) == 0 && err == GIII_ERR_CORRUPT);
    /* Fragmented control frame and truncated stream (EOF mid-message). */
    w = stream_start();
    w += frame(stream + w, false, 9, "x", 1);
    CHECK(run_ws(net, owner, p, w, 64, msgs, 8, &err) == 0 && err == GIII_ERR_CORRUPT);
    w = stream_start();
    w += frame(stream + w, false, 1, "ab", 2);
    CHECK(run_ws(net, owner, p, w, 64, msgs, 8, &err) == 0 && err == GIII_ERR_CORRUPT);
    CHECK(p->state == GIII_PROTOCOL_FAILED);
    /* Close frame inside a fragmented message is delivered; the message is then cut. */
    w = stream_start();
    w += frame(stream + w, false, 1, "ab", 2);
    w += frame(stream + w, true, 8, "\x03\xe8", 2);
    CHECK(run_ws(net, owner, p, w, 64, msgs, 8, &err) == 1 && msgs[0].op == 8 && msgs[0].len == 2);
    CHECK(err == GIII_ERR_CORRUPT);
    /* HTTP chunked over the transport (fake peer returns 3 bytes per read). */
    static const char response[] =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
        "5;a=b\r\nhello\r\n7\r\n, world\r\n0\r\nT: 1\r\n\r\nGARBAGE";
    for (int cut = 0; cut < 2; cut++) {
        input = response;
        input_len = sizeof(response) - 1;
        if (cut)
            input_len -= 12; /* peer closes before the terminating CRLF */
        input_pos = 0;
        CHECK(giii_protocol_open(p, net, owner, GIII_PROTOCOL_HTTP, "example.com", 443, "/", NULL,
                                 0, 1000) == GIII_OK);
        char body[32];
        size_t got = 0;
        int32_t last = 0;
        for (int i = 0;
             i < 400 && p->state != GIII_PROTOCOL_DONE && p->state != GIII_PROTOCOL_FAILED; i++) {
            giii_net_tick(net, i);
            giii_protocol_tick(p, i);
            if (p->state != GIII_PROTOCOL_READY && p->state != GIII_PROTOCOL_DONE)
                continue;
            last = giii_protocol_recv(p, body + got, 4, NULL);
            if (last > 0)
                got += (size_t)last;
        }
        if (!cut) {
            CHECK(p->state == GIII_PROTOCOL_DONE && p->status == 200);
            CHECK(got == 12 && memcmp(body, "hello, world", 12) == 0);
        } else {
            CHECK(p->state == GIII_PROTOCOL_FAILED && p->err == GIII_ERR_CORRUPT);
        }
    }
    /* Malformed chunk size fails the protocol. */
    static const char bad[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n";
    input = bad;
    input_len = sizeof(bad) - 1;
    input_pos = 0;
    CHECK(giii_protocol_open(p, net, owner, GIII_PROTOCOL_HTTP, "example.com", 443, "/", NULL, 0,
                             1000) == GIII_OK);
    for (int i = 0; i < 400 && p->state != GIII_PROTOCOL_FAILED; i++) {
        char b[8];
        giii_net_tick(net, i);
        giii_protocol_tick(p, i);
        if (p->state == GIII_PROTOCOL_READY || p->state == GIII_PROTOCOL_DONE)
            (void)giii_protocol_recv(p, b, sizeof(b), NULL);
    }
    CHECK(p->state == GIII_PROTOCOL_FAILED && p->err == GIII_ERR_CORRUPT);
    giii_protocol_close(p);
    free(p);
    eof = false;
}
static void test_transport(void)
{
    eof = false;
    giii_platform_fake_t fake;
    giii_platform_t plat;
    giii_platform_fake_init(&fake, &plat);
    giii_supervisor_t sup;
    giii_app_instance_t apps[1];
    giii_supervisor_config_t cfg = {.platform = &plat, .max_apps = 1, .mem_pool_bytes = 1000};
    giii_sup_init(&sup, &cfg, apps);
    const giii_runtime_t rt = {.name = "test", .create = create, .deliver = deliver};
    CHECK(giii_sup_add_runtime(&sup, &rt) == GIII_OK);
    const giii_app_desc_t app = {.id = "test.net",
                                 .sdk_min = GIII_SDK_VERSION,
                                 .runtime = "test",
                                 .permissions = GIII_PERM_NETWORK};
    giii_owner_t owner;
    char why[64];
    CHECK(giii_sup_launch(&sup, &app, true, &owner, why, sizeof(why)) == GIII_OK);
    CHECK(giii_sup_grant(&sup, owner, GIII_PERM_NETWORK) == GIII_OK);
    giii_net_t net;
    giii_net_config_t nc = {.sup = &sup,
                            .backend = {.open = fake_open,
                                        .poll = fake_poll,
                                        .send = fake_send,
                                        .recv = fake_recv,
                                        .close = fake_close,
                                        .tls = true}};
    CHECK(giii_net_init(&net, &nc) == GIII_OK);
    CHECK(giii_net_attach(&net) == GIII_OK);
    input = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
    input_pos = sent = closed = 0;
    giii_protocol_t p;
    CHECK(giii_protocol_open(&p, &net, owner, GIII_PROTOCOL_HTTP, "example.com", 443, "/", NULL, 0,
                             1000) == GIII_OK);
    for (int i = 0; i < 100 && p.state != GIII_PROTOCOL_READY; i++) {
        giii_net_tick(&net, i);
        giii_protocol_tick(&p, i);
    }
    CHECK(p.state == GIII_PROTOCOL_READY && p.status == 200 && sent > 0);
    char body[8];
    size_t got = 0;
    for (int i = 0; i < 100 && p.state != GIII_PROTOCOL_DONE; i++) {
        giii_protocol_tick(&p, i);
        int32_t n = giii_protocol_recv(&p, body + got, sizeof(body) - got, NULL);
        CHECK(n >= 0);
        if (n > 0)
            got += (size_t)n;
    }
    CHECK(got == 5 && memcmp(body, "hello", 5) == 0 && closed == 1);
    CHECK(giii_protocol_open(&p, &net, owner, GIII_PROTOCOL_HTTP, "example.com", 443, "/", NULL, 0,
                             1) == GIII_OK);
    giii_protocol_tick(&p, 1000);
    CHECK(p.state == GIII_PROTOCOL_FAILED && p.err == GIII_ERR_TIMEOUT && closed == 2);
    const uint8_t ws_nonce[] = "the sample nonce";
    input = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: keep-alive, "
            "Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n\x81\x02hi";
    input_pos = 0;
    CHECK(giii_protocol_open(&p, &net, owner, GIII_PROTOCOL_WS, "example.com", 443, "/chat",
                             ws_nonce, 0, 1000) == GIII_OK);
    for (int i = 0; i < 200 && p.state != GIII_PROTOCOL_READY; i++) {
        giii_net_tick(&net, i);
        giii_protocol_tick(&p, i);
    }
    CHECK(p.state == GIII_PROTOCOL_READY);
    uint8_t opcode = 0;
    int32_t received = GIII_ERR_AGAIN;
    for (int i = 0; i < 10 && received == GIII_ERR_AGAIN; i++) {
        giii_protocol_tick(&p, i);
        received = giii_protocol_recv(&p, body, sizeof(body), &opcode);
    }
    CHECK(received == 2 && opcode == 1 && memcmp(body, "hi", 2) == 0);
    const uint8_t mask[] = {1, 2, 3, 4};
    size_t before = sent;
    CHECK(giii_protocol_send(&p, 1, mask, "hello", 5) == GIII_OK);
    CHECK(giii_protocol_send(&p, 1, mask, "hello", 5) == GIII_ERR_AGAIN);
    for (int i = 0; i < 10 && p.tx_len; i++)
        giii_protocol_tick(&p, i);
    CHECK(sent == before + 11 && p.tx_len == 0);
    giii_protocol_close(&p);
    CHECK(closed == 3);
    CHECK(giii_protocol_open(&p, &net, owner, GIII_PROTOCOL_HTTP, "example.com", 443, "/", NULL, 0,
                             1000) == GIII_OK);
    giii_sup_revoke(&sup, owner, GIII_PERM_NETWORK);
    giii_protocol_tick(&p, 1);
    CHECK(p.state == GIII_PROTOCOL_FAILED && closed == 4);
    char key[25], accept[29];
    const uint8_t nonce[] = "the sample nonce";
    CHECK(giii_ws_nonce(nonce, key, accept) == GIII_OK);
    CHECK(strcmp(key, "dGhlIHNhbXBsZSBub25jZQ==") == 0);
    CHECK(strcmp(accept, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);
    CHECK(giii_sup_grant(&sup, owner, GIII_PERM_NETWORK) == GIII_OK);
    eof = true;
    const char *http_eof[] = {"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello",
                              "HTTP/1.1 200 OK\r\n\r\nhello"};
    for (size_t j = 0; j < 2; j++) {
        input = http_eof[j];
        input_len = strlen(input);
        input_pos = 0;
        CHECK(giii_protocol_open(&p, &net, owner, GIII_PROTOCOL_HTTP, "example.com", 443, "/", NULL,
                                 0, 1000) == GIII_OK);
        for (int i = 0; i < 200 && p.socket; i++) {
            giii_net_tick(&net, i);
            giii_protocol_tick(&p, i);
        }
        CHECK(p.socket == 0 && p.rx_len == 5);
        CHECK(giii_protocol_recv(&p, body, sizeof(body), NULL) == 5);
        CHECK(memcmp(body, "hello", 5) == 0 && p.state == GIII_PROTOCOL_DONE);
        CHECK(giii_protocol_recv(&p, body, sizeof(body), NULL) == 0);
    }
    static const char upgrade[] =
        "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n";
    /* Data and empty close frame must both survive transport retirement. */
    const uint8_t frames[] = {0x81, 2, 'h', 'i', 0x88, 0};
    char final[sizeof(upgrade) + sizeof(frames)];
    memcpy(final, upgrade, sizeof(upgrade) - 1);
    memcpy(final + sizeof(upgrade) - 1, frames, sizeof(frames));
    input = final;
    input_len = sizeof(upgrade) - 1 + sizeof(frames);
    input_pos = 0;
    CHECK(giii_protocol_open(&p, &net, owner, GIII_PROTOCOL_WS, "example.com", 443, "/chat",
                             ws_nonce, 0, 1000) == GIII_OK);
    for (int i = 0; i < 200 && p.socket; i++) {
        giii_net_tick(&net, i);
        giii_protocol_tick(&p, i);
    }
    CHECK(p.state == GIII_PROTOCOL_DONE && p.rx_len == sizeof(frames));
    CHECK(giii_protocol_recv(&p, body, sizeof(body), &opcode) == 2);
    CHECK(opcode == 1 && memcmp(body, "hi", 2) == 0);
    CHECK(giii_protocol_recv(&p, body, sizeof(body), &opcode) == 0 && opcode == 8);
    CHECK(giii_protocol_recv(&p, body, sizeof(body), &opcode) == 0 && opcode == 0);
    /* A complete frame is delivered before a truncated trailing frame errors. */
    final[sizeof(upgrade) - 1 + 4] = (char)0x81;
    final[sizeof(upgrade) - 1 + 5] = 2;
    input_pos = 0;
    CHECK(giii_protocol_open(&p, &net, owner, GIII_PROTOCOL_WS, "example.com", 443, "/chat",
                             ws_nonce, 0, 1000) == GIII_OK);
    for (int i = 0; i < 200 && p.socket; i++) {
        giii_net_tick(&net, i);
        giii_protocol_tick(&p, i);
    }
    CHECK(giii_protocol_recv(&p, body, sizeof(body), &opcode) == 2 && opcode == 1);
    CHECK(giii_protocol_recv(&p, body, sizeof(body), &opcode) == GIII_ERR_CORRUPT);
    CHECK(p.state == GIII_PROTOCOL_FAILED && p.err == GIII_ERR_CORRUPT);
    test_streams(&net, owner);
    eof = false;
}
int main(void)
{
    RUN(test_http);
    RUN(test_chunked);
    RUN(test_ws);
    RUN(test_ws_frames);
    RUN(test_transport);
    TEST_EXIT();
}
