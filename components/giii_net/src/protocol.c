#include "giii/net/protocol.h"
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static bool token(const char *s)
{
    if (!s || !*s)
        return false;
    for (; *s; s++)
        if ((unsigned char)*s <= 32 || (unsigned char)*s >= 127)
            return false;
    return true;
}
static bool host_ok(const char *s)
{
    if (!token(s) || strlen(s) > 253)
        return false;
    for (; *s; s++)
        if (!(isalnum((unsigned char)*s) || *s == '.' || *s == '-' || *s == ':' || *s == '[' ||
              *s == ']'))
            return false;
    return true;
}
static int32_t written(int n, size_t cap)
{
    return n < 0 ? GIII_ERR_IO : (size_t)n >= cap ? GIII_ERR_OVERFLOW : n;
}
int32_t giii_http_get_request(const char *host, const char *path, void *out, size_t cap)
{
    if (!host_ok(host) || !token(path) || path[0] != '/' || !out || cap == 0)
        return GIII_ERR_INVALID_ARG;
    return written(
        snprintf(out, cap, "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host),
        cap);
}
static bool equal(const uint8_t *p, size_t n, const char *s)
{
    if (strlen(s) != n)
        return false;
    for (size_t i = 0; i < n; i++)
        if (tolower(p[i]) != tolower((unsigned char)s[i]))
            return false;
    return true;
}
static int32_t header_end(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i + 3 < n && i + 4 <= GIII_HTTP_HEADER_MAX; i++)
        if (memcmp(p + i, "\r\n\r\n", 4) == 0)
            return (int32_t)(i + 4);
    return n >= GIII_HTTP_HEADER_MAX ? GIII_ERR_OVERFLOW : GIII_ERR_AGAIN;
}
static bool field(const uint8_t *p, size_t n, const char *name, const uint8_t **v, size_t *vl)
{
    size_t i = 0;
    while (i + 1 < n) {
        size_t start = i;
        while (i + 1 < n && !(p[i] == '\r' && p[i + 1] == '\n'))
            i++;
        size_t end = i;
        i += 2;
        size_t colon = start;
        while (colon < end && p[colon] != ':')
            colon++;
        if (colon < end && equal(p + start, colon - start, name)) {
            start = colon + 1;
            while (start < end && (p[start] == ' ' || p[start] == '\t'))
                start++;
            while (end > start && (p[end - 1] == ' ' || p[end - 1] == '\t'))
                end--;
            *v = p + start;
            *vl = end - start;
            return true;
        }
    }
    return false;
}
static unsigned field_count(const uint8_t *p, size_t n, const char *name)
{
    unsigned count = 0;
    size_t i = 0;
    while (i + 1 < n) {
        size_t start = i;
        while (i + 1 < n && !(p[i] == '\r' && p[i + 1] == '\n'))
            i++;
        size_t end = i;
        i += 2;
        size_t colon = start;
        while (colon < end && p[colon] != ':')
            colon++;
        if (colon < end && equal(p + start, colon - start, name))
            count++;
    }
    return count;
}
static bool contains_token(const uint8_t *p, size_t n, const char *name)
{
    size_t i = 0;
    while (i < n) {
        while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == ','))
            i++;
        size_t start = i;
        while (i < n && p[i] != ',')
            i++;
        size_t end = i;
        while (end > start && (p[end - 1] == ' ' || p[end - 1] == '\t'))
            end--;
        if (equal(p + start, end - start, name))
            return true;
    }
    return false;
}
int32_t giii_http_response(const void *data, size_t len, uint16_t *status, uint64_t *length)
{
    if (!data || !status || !length)
        return GIII_ERR_INVALID_ARG;
    const uint8_t *p = data;
    int32_t end = header_end(p, len);
    if (end < 0)
        return end;
    if (end < 16 || (memcmp(p, "HTTP/1.1 ", 9) != 0 && memcmp(p, "HTTP/1.0 ", 9) != 0) ||
        p[9] < '1' || p[9] > '5' || !isdigit(p[10]) || !isdigit(p[11]) || p[12] != ' ')
        return GIII_ERR_CORRUPT;
    const uint8_t *v;
    size_t n;
    bool chunked = false;
    if (field(p, (size_t)end, "transfer-encoding", &v, &n)) {
        /* Smuggling guard: one coding list, never alongside Content-Length. */
        if (field_count(p, (size_t)end, "transfer-encoding") > 1 ||
            field_count(p, (size_t)end, "content-length") > 0)
            return GIII_ERR_CORRUPT;
        if (!equal(v, n, "chunked"))
            return GIII_ERR_UNSUPPORTED;
        chunked = true;
    }
    if (field_count(p, (size_t)end, "content-length") > 1)
        return GIII_ERR_CORRUPT;
    uint64_t l = chunked ? GIII_HTTP_LENGTH_CHUNKED : UINT64_MAX;
    if (field(p, (size_t)end, "content-length", &v, &n)) {
        if (!n)
            return GIII_ERR_CORRUPT;
        l = 0;
        for (size_t i = 0; i < n; i++) {
            if (!isdigit(v[i]) || l > (UINT64_MAX - (uint64_t)(v[i] - '0')) / 10)
                return GIII_ERR_CORRUPT;
            l = l * 10 + (uint64_t)(v[i] - '0');
        }
        if (l >= GIII_HTTP_LENGTH_CHUNKED)
            return GIII_ERR_CORRUPT; /* collides with the chunked/until-close markers */
    }
    *status = (uint16_t)((p[9] - '0') * 100 + (p[10] - '0') * 10 + p[11] - '0');
    *length = l;
    return end;
}
enum {
    CH_SIZE,       /* hex digits */
    CH_EXT,        /* skipping BWS / chunk extension up to CR */
    CH_SIZE_LF,    /* LF ending the size line */
    CH_DATA,       /* chunk payload */
    CH_DATA_CR,    /* CR after payload */
    CH_DATA_LF,    /* LF after payload */
    CH_TRAILER,    /* start of a trailer line (or the final empty line) */
    CH_TRAILER_SK, /* inside a trailer line */
    CH_TRAILER_LF, /* LF ending a trailer line */
    CH_END_LF,     /* LF of the final empty line */
    CH_DONE
};
static int hex_value(uint8_t c)
{
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}
bool giii_http_chunk_done(const giii_http_chunk_t *c)
{
    return c && c->state == CH_DONE;
}
int32_t giii_http_chunk_decode(giii_http_chunk_t *c, const void *in, size_t in_len, size_t *used,
                               void *out, size_t out_cap)
{
    if (!c || !used || (!in && in_len) || (!out && out_cap))
        return GIII_ERR_INVALID_ARG;
    const uint8_t *p = in;
    uint8_t *o = out;
    size_t i = 0, w = 0;
    while (i < in_len && c->state != CH_DONE) {
        uint8_t b = p[i];
        switch (c->state) {
        case CH_SIZE: {
            int d = hex_value(b);
            if (d >= 0) {
                if (c->left >> 60)
                    return GIII_ERR_OVERFLOW;
                if (++c->bytes > GIII_HTTP_CHUNK_LINE_MAX)
                    return GIII_ERR_CORRUPT; /* endless leading zeros */
                c->left = c->left << 4 | (uint64_t)d;
                c->digits = 1;
            } else if (c->digits && b == '\r') {
                c->state = CH_SIZE_LF;
            } else if (c->digits && (b == ';' || b == ' ' || b == '\t')) {
                c->state = CH_EXT;
            } else {
                return GIII_ERR_CORRUPT; /* no size digits yet, or not part of a size line */
            }
            i++;
            break;
        }
        case CH_EXT:
            if (b == '\r')
                c->state = CH_SIZE_LF;
            else if ((b < 0x20 && b != '\t') || b == 0x7f || ++c->bytes > GIII_HTTP_CHUNK_LINE_MAX)
                return GIII_ERR_CORRUPT;
            i++;
            break;
        case CH_SIZE_LF:
            if (b != '\n')
                return GIII_ERR_CORRUPT;
            c->digits = 0;
            c->bytes = 0;
            c->state = c->left ? CH_DATA : CH_TRAILER;
            i++;
            break;
        case CH_DATA: {
            size_t n = in_len - i;
            if (n > out_cap - w)
                n = out_cap - w;
            if (n > c->left)
                n = (size_t)c->left;
            if (!n)
                goto stop; /* output full */
            memcpy(o + w, p + i, n);
            w += n;
            i += n;
            c->left -= n;
            if (!c->left)
                c->state = CH_DATA_CR;
            break;
        }
        case CH_DATA_CR:
            if (b != '\r')
                return GIII_ERR_CORRUPT;
            c->state = CH_DATA_LF;
            i++;
            break;
        case CH_DATA_LF:
            if (b != '\n')
                return GIII_ERR_CORRUPT;
            c->state = CH_SIZE;
            i++;
            break;
        case CH_TRAILER:
            if (b == '\r')
                c->state = CH_END_LF;
            else
                c->state = CH_TRAILER_SK;
            goto trailer_byte;
        case CH_TRAILER_SK:
            if (b == '\r')
                c->state = CH_TRAILER_LF;
        trailer_byte:
            if (++c->bytes > GIII_HTTP_TRAILER_MAX)
                return GIII_ERR_OVERFLOW;
            i++;
            break;
        case CH_TRAILER_LF:
            if (b != '\n')
                return GIII_ERR_CORRUPT;
            c->state = CH_TRAILER;
            i++;
            break;
        case CH_END_LF:
            if (b != '\n')
                return GIII_ERR_CORRUPT;
            c->state = CH_DONE;
            i++;
            break;
        default:
            return GIII_ERR_CORRUPT;
        }
    }
stop:
    *used = i;
    return (int32_t)w;
}
static bool b64(const char *s, size_t n)
{
    if (!s || strlen(s) != n)
        return false;
    for (size_t i = 0; i < n; i++)
        if (!(isalnum((unsigned char)s[i]) || s[i] == '+' || s[i] == '/' || s[i] == '='))
            return false;
    return true;
}
int32_t giii_ws_upgrade_request(const char *host, const char *path, const char *key, void *out,
                                size_t cap)
{
    if (!host_ok(host) || !token(path) || path[0] != '/' || !b64(key, 24) ||
        strcmp(key + 22, "==") != 0 || !out || !cap)
        return GIII_ERR_INVALID_ARG;
    return written(snprintf(out, cap,
                            "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: "
                            "Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: %s\r\n\r\n",
                            path, host, key),
                   cap);
}
int32_t giii_ws_upgrade_response(const void *data, size_t len, const char *accept)
{
    if (!b64(accept, 28))
        return GIII_ERR_INVALID_ARG;
    uint16_t status;
    uint64_t length;
    int32_t end = giii_http_response(data, len, &status, &length);
    if (end < 0)
        return end;
    const uint8_t *v;
    size_t n;
    if (status != 101 || !field(data, (size_t)end, "upgrade", &v, &n) ||
        !equal(v, n, "websocket") || !field(data, (size_t)end, "connection", &v, &n) ||
        !contains_token(v, n, "upgrade") ||
        !field(data, (size_t)end, "sec-websocket-accept", &v, &n) || n != 28 ||
        memcmp(v, accept, n) != 0)
        return GIII_ERR_CORRUPT;
    return end;
}
static bool opcode_ok(uint8_t op)
{
    return op == 1 || op == 2 || op == 8 || op == 9 || op == 10;
}
int32_t giii_ws_encode(uint8_t op, const uint8_t mask[4], const void *data, size_t len, void *out,
                       size_t cap)
{
    if (!opcode_ok(op) || !mask || !out || (!data && len))
        return GIII_ERR_INVALID_ARG;
    if (len > GIII_WS_PAYLOAD_MAX || (op >= 8 && len > 125))
        return GIII_ERR_OVERFLOW;
    size_t h = len < 126 ? 2 : 4;
    if (cap < h + 4 + len)
        return GIII_ERR_OVERFLOW;
    uint8_t *p = out;
    p[0] = (uint8_t)(0x80 | op);
    p[1] = (uint8_t)(0x80 | (len < 126 ? len : 126));
    if (h == 4) {
        p[2] = (uint8_t)(len >> 8);
        p[3] = (uint8_t)len;
    }
    memcpy(p + h, mask, 4);
    for (size_t i = 0; i < len; i++)
        p[h + 4 + i] = ((const uint8_t *)data)[i] ^ mask[i % 4];
    return (int32_t)(h + 4 + len);
}
/* Validates the frame header only; h and l are header and payload sizes. */
static int32_t ws_header(const uint8_t *p, size_t len, bool *fin, uint8_t *op, size_t *h, size_t *l)
{
    if (len < 2)
        return GIII_ERR_AGAIN;
    uint8_t o = p[0] & 15;
    if ((p[0] & 0x70) || (p[1] & 0x80) || (o != 0 && !opcode_ok(o)) || (o >= 8 && !(p[0] & 0x80)))
        return GIII_ERR_CORRUPT;
    size_t hh = 2, ll = p[1] & 127;
    if (ll == 127)
        return GIII_ERR_OVERFLOW;
    if (ll == 126) {
        if (len < 4)
            return GIII_ERR_AGAIN;
        hh = 4;
        ll = (size_t)p[2] * 256 + p[3];
        if (ll < 126)
            return GIII_ERR_CORRUPT;
    }
    if (ll > GIII_WS_PAYLOAD_MAX || (o >= 8 && ll > 125))
        return GIII_ERR_OVERFLOW;
    if (o == 8 && ll == 1)
        return GIII_ERR_CORRUPT;
    *fin = p[0] & 0x80;
    *op = o;
    *h = hh;
    *l = ll;
    return GIII_OK;
}
int32_t giii_ws_decode_frame(const void *data, size_t len, bool *fin, uint8_t *op,
                             const uint8_t **payload, size_t *n)
{
    if (!data || !fin || !op || !payload || !n)
        return GIII_ERR_INVALID_ARG;
    size_t h, l;
    int32_t r = ws_header(data, len, fin, op, &h, &l);
    if (r < 0)
        return r;
    if (len < h + l)
        return GIII_ERR_AGAIN;
    *payload = (const uint8_t *)data + h;
    *n = l;
    return (int32_t)(h + l);
}
int32_t giii_ws_decode(const void *data, size_t len, uint8_t *op, const uint8_t **payload,
                       size_t *n)
{
    bool fin;
    int32_t r = giii_ws_decode_frame(data, len, &fin, op, payload, n);
    if (r < 0)
        return r;
    if (*op == 0)
        return GIII_ERR_CORRUPT;
    return fin ? r : GIII_ERR_UNSUPPORTED;
}

static uint32_t rol(uint32_t v, unsigned n)
{
    return (v << n) | (v >> (32 - n));
}
static void sha1(const uint8_t *in, size_t n, uint8_t digest[20])
{
    /* RFC6455 key+GUID is 60 bytes, hence exactly two padded SHA1 blocks. */
    uint8_t blocks[128] = {0};
    memcpy(blocks, in, n);
    blocks[n] = 0x80;
    uint64_t bits = (uint64_t)n * 8;
    for (unsigned i = 0; i < 8; i++)
        blocks[127 - i] = (uint8_t)(bits >> (8 * i));
    uint32_t h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    for (size_t block = 0; block < 2; block++) {
        uint32_t w[80];
        for (unsigned i = 0; i < 16; i++) {
            const uint8_t *p = blocks + block * 64 + (size_t)i * 4;
            w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
        }
        for (unsigned i = 16; i < 80; i++)
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (unsigned i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5a827999;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ed9eba1;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8f1bbcdc;
            } else {
                f = b ^ c ^ d;
                k = 0xca62c1d6;
            }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rol(b, 30);
            b = a;
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
    for (unsigned i = 0; i < 20; i++)
        digest[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
}
static void base64(const uint8_t *in, size_t n, char *out)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t at = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n)
            v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < n)
            v |= in[i + 2];
        out[at++] = alphabet[v >> 18];
        out[at++] = alphabet[(v >> 12) & 63];
        out[at++] = (char)(i + 1 < n ? alphabet[(v >> 6) & 63] : '=');
        out[at++] = (char)(i + 2 < n ? alphabet[v & 63] : '=');
    }
    out[at] = 0;
}
giii_err_t giii_ws_nonce(const uint8_t nonce[16], char key[25], char accept[29])
{
    if (!nonce || !key || !accept)
        return GIII_ERR_INVALID_ARG;
    base64(nonce, 16, key);
    uint8_t challenge[61];
    memcpy(challenge, key, 24);
    static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    memcpy(challenge + 24, guid, sizeof(guid));
    uint8_t digest[20];
    sha1(challenge, sizeof(challenge) - 1, digest);
    base64(digest, 20, accept);
    return GIII_OK;
}
void giii_protocol_close(giii_protocol_t *p)
{
    if (!p)
        return;
    if (p->net && p->socket)
        (void)giii_net_close(p->net, p->owner, p->socket);
    p->socket = 0;
    p->state = GIII_PROTOCOL_DONE;
    p->tx_len = p->tx_pos = p->rx_len = p->msg_len = 0;
    p->msg_op = 0;
}
static void protocol_fail(giii_protocol_t *p, giii_err_t err)
{
    giii_protocol_close(p);
    p->state = GIII_PROTOCOL_FAILED;
    p->err = err;
}
giii_err_t giii_protocol_open(giii_protocol_t *p, giii_net_t *net, giii_owner_t owner, uint8_t kind,
                              const char *host, uint16_t port, const char *path,
                              const uint8_t nonce[16], int64_t now, uint32_t timeout)
{
    if (!p || !net || (kind != GIII_PROTOCOL_HTTP && kind != GIII_PROTOCOL_WS))
        return GIII_ERR_INVALID_ARG;
    memset(p, 0, sizeof(*p));
    p->net = net;
    p->owner = owner;
    p->kind = kind;
    int32_t n;
    if (kind == GIII_PROTOCOL_WS) {
        char key[25];
        giii_err_t e = giii_ws_nonce(nonce, key, p->accept);
        if (e)
            return e;
        n = giii_ws_upgrade_request(host, path, key, p->tx, GIII_HTTP_HEADER_MAX);
    } else
        n = giii_http_get_request(host, path, p->tx, GIII_HTTP_HEADER_MAX);
    if (n < 0)
        return (giii_err_t)n;
    p->tx_len = (size_t)n;
    p->remaining = UINT64_MAX;
    p->deadline_us = now + (int64_t)(timeout ? timeout : 15000) * 1000;
    giii_err_t e =
        giii_net_open(net, owner, GIII_SOCK_TLS, host, port, timeout, &p->socket, NULL, 0);
    if (e) {
        p->state = GIII_PROTOCOL_FAILED;
        p->err = e;
        return e;
    }
    return GIII_OK;
}
void giii_protocol_tick(giii_protocol_t *p, int64_t now)
{
    if (!p || p->state >= GIII_PROTOCOL_DONE)
        return;
    if (now >= p->deadline_us &&
        (p->state != GIII_PROTOCOL_READY || p->kind == GIII_PROTOCOL_HTTP)) {
        protocol_fail(p, GIII_ERR_TIMEOUT);
        return;
    }
    const giii_sock_t *s = giii_net_sock(p->net, p->socket);
    if (!s) {
        if (!giii_sup_has_perm(p->net->sup, p->owner, GIII_PERM_NETWORK)) {
            protocol_fail(p, GIII_ERR_DENIED);
            return;
        }
        p->socket = 0;
        if (p->kind == GIII_PROTOCOL_WS && p->state == GIII_PROTOCOL_READY) {
            /* Retain final frames after the broker retires the transport. recv
             * drains complete frames and reports a truncated final frame. */
            p->state = GIII_PROTOCOL_DONE;
            p->tx_len = p->tx_pos = 0;
            return;
        }
        if (p->kind == GIII_PROTOCOL_HTTP && p->state == GIII_PROTOCOL_READY &&
            p->remaining != UINT64_MAX && p->rx_len >= p->remaining)
            return; /* Fully buffered body may be consumed after peer close. */
        /* Until-close and chunked bodies end here; recv rejects a truncated chunked one. */
        if (p->kind == GIII_PROTOCOL_HTTP && p->state == GIII_PROTOCOL_READY &&
            (p->remaining == UINT64_MAX || p->remaining == GIII_HTTP_LENGTH_CHUNKED))
            p->state = GIII_PROTOCOL_DONE;
        else
            protocol_fail(p, GIII_ERR_IO);
        return;
    }
    if (!s->connected)
        return;
    if (p->state == GIII_PROTOCOL_CONNECTING)
        p->state = GIII_PROTOCOL_HEADERS;
    if (p->tx_pos < p->tx_len) {
        int32_t n =
            giii_net_send(p->net, p->owner, p->socket, p->tx + p->tx_pos, p->tx_len - p->tx_pos);
        if (n < 0) {
            protocol_fail(p, (giii_err_t)n);
            return;
        }
        p->tx_pos += (size_t)n;
        if (p->tx_pos < p->tx_len)
            return;
        p->tx_len = p->tx_pos = 0;
    }
    if (p->rx_len < sizeof(p->rx)) {
        int32_t n = giii_net_recv(p->net, p->owner, p->socket, p->rx + p->rx_len,
                                  sizeof(p->rx) - p->rx_len);
        if (n < 0 && n != GIII_ERR_AGAIN) {
            protocol_fail(p, (giii_err_t)n);
            return;
        }
        if (n > 0)
            p->rx_len += (size_t)n;
    }
    if (p->state == GIII_PROTOCOL_HEADERS) {
        int32_t n = p->kind == GIII_PROTOCOL_WS
                        ? giii_ws_upgrade_response(p->rx, p->rx_len, p->accept)
                        : giii_http_response(p->rx, p->rx_len, &p->status, &p->remaining);
        if (n == GIII_ERR_AGAIN)
            return;
        if (n < 0) {
            protocol_fail(p, (giii_err_t)n);
            return;
        }
        memmove(p->rx, p->rx + n, p->rx_len - (size_t)n);
        p->rx_len -= (size_t)n;
        p->state = GIII_PROTOCOL_READY;
        if (p->kind == GIII_PROTOCOL_HTTP && p->remaining == 0)
            giii_protocol_close(p);
    }
}
/* One message per call. rx = [partial message][raw frames]: data fragments are
 * compacted onto the partial message in place, so reassembly needs no extra buffer. */
static int32_t ws_recv(giii_protocol_t *p, void *out, size_t cap, uint8_t *opcode)
{
    for (;;) {
        uint8_t *raw = p->rx + p->msg_len;
        size_t raw_len = p->rx_len - p->msg_len;
        if (p->state == GIII_PROTOCOL_DONE && raw_len == 0) {
            if (p->msg_op) { /* EOF inside a fragmented message */
                protocol_fail(p, GIII_ERR_CORRUPT);
                return GIII_ERR_CORRUPT;
            }
            *opcode = 0;
            return 0;
        }
        bool fin = false;
        uint8_t op = 0;
        size_t h = 0, l = 0;
        int32_t r = ws_header(raw, raw_len, &fin, &op, &h, &l);
        if (r == GIII_OK) {
            if (op == 0 ? !p->msg_op : (op < 8 && p->msg_op))
                r = GIII_ERR_CORRUPT; /* continuation without start / new message mid-message */
            else if (op < 8 && p->msg_len + l > GIII_WS_MESSAGE_MAX)
                r = GIII_ERR_OVERFLOW; /* checked on the header, before the frame is buffered */
            else if (raw_len < h + l)
                r = GIII_ERR_AGAIN;
        }
        if (r < 0) {
            if (r == GIII_ERR_AGAIN && p->state == GIII_PROTOCOL_DONE)
                r = GIII_ERR_CORRUPT;
            if (r != GIII_ERR_AGAIN)
                protocol_fail(p, (giii_err_t)r);
            return r;
        }
        const uint8_t *payload = raw + h;
        size_t frame = h + l;
        if (op >= 8) { /* control frames may sit between fragments; the message stays put */
            if (l > cap)
                return GIII_ERR_OVERFLOW;
            if (l)
                memcpy(out, payload, l);
            memmove(raw, raw + frame, raw_len - frame);
            p->rx_len -= frame;
            *opcode = op;
            return (int32_t)l;
        }
        if (!fin) {
            if (!p->msg_op)
                p->msg_op = op;
            memmove(raw, payload, raw_len - h);
            p->msg_len += l;
            p->rx_len -= h;
            continue;
        }
        size_t total = p->msg_len + l;
        if (total > cap)
            return GIII_ERR_OVERFLOW; /* nothing consumed: retry with a larger buffer */
        if (total) {
            memcpy(out, p->rx, p->msg_len);
            memcpy((uint8_t *)out + p->msg_len, payload, l);
        }
        *opcode = op ? op : p->msg_op;
        size_t used = p->msg_len + frame;
        memmove(p->rx, p->rx + used, p->rx_len - used);
        p->rx_len -= used;
        p->msg_len = 0;
        p->msg_op = 0;
        return (int32_t)total;
    }
}
int32_t giii_protocol_recv(giii_protocol_t *p, void *out, size_t cap, uint8_t *opcode)
{
    if (!p || (!out && cap))
        return GIII_ERR_INVALID_ARG;
    if (p->state == GIII_PROTOCOL_FAILED)
        return p->err;
    if (!giii_sup_has_perm(p->net->sup, p->owner, GIII_PERM_NETWORK)) {
        protocol_fail(p, GIII_ERR_DENIED);
        return GIII_ERR_DENIED;
    }
    if (p->state != GIII_PROTOCOL_READY && p->state != GIII_PROTOCOL_DONE)
        return GIII_ERR_AGAIN;
    size_t n = p->rx_len, consumed;
    const uint8_t *src = p->rx;
    if (p->kind == GIII_PROTOCOL_WS) {
        if (!opcode)
            return GIII_ERR_INVALID_ARG;
        return ws_recv(p, out, cap, opcode);
    } else if (p->remaining == GIII_HTTP_LENGTH_CHUNKED) {
        int32_t r = giii_http_chunk_decode(&p->chunk, p->rx, p->rx_len, &consumed, out, cap);
        if (r < 0) {
            protocol_fail(p, (giii_err_t)r);
            return r;
        }
        memmove(p->rx, p->rx + consumed, p->rx_len - consumed);
        p->rx_len -= consumed;
        if (giii_http_chunk_done(&p->chunk))
            giii_protocol_close(p);
        else if (r == 0 && p->rx_len == 0 && p->state == GIII_PROTOCOL_DONE) {
            protocol_fail(p, GIII_ERR_CORRUPT); /* peer closed inside the chunked body */
            return GIII_ERR_CORRUPT;
        }
        return r;
    } else {
        if (n > cap)
            n = cap;
        if (p->remaining != UINT64_MAX && n > p->remaining)
            n = (size_t)p->remaining;
        consumed = n;
    }
    if (n)
        memcpy(out, src, n);
    memmove(p->rx, p->rx + consumed, p->rx_len - consumed);
    p->rx_len -= consumed;
    if (p->kind == GIII_PROTOCOL_HTTP && p->remaining != UINT64_MAX) {
        p->remaining -= n;
        if (!p->remaining)
            giii_protocol_close(p);
    }
    return (int32_t)n;
}
giii_err_t giii_protocol_send(giii_protocol_t *p, uint8_t opcode, const uint8_t mask[4],
                              const void *data, size_t len)
{
    if (!p || p->kind != GIII_PROTOCOL_WS || p->state != GIII_PROTOCOL_READY)
        return GIII_ERR_STATE;
    if (!giii_sup_has_perm(p->net->sup, p->owner, GIII_PERM_NETWORK)) {
        protocol_fail(p, GIII_ERR_DENIED);
        return GIII_ERR_DENIED;
    }
    if (p->tx_len)
        return GIII_ERR_AGAIN;
    int32_t n = giii_ws_encode(opcode, mask, data, len, p->tx, sizeof(p->tx));
    if (n < 0)
        return (giii_err_t)n;
    p->tx_len = (size_t)n;
    p->tx_pos = 0;
    return GIII_OK;
}
