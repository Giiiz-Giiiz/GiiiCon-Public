#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/crypto.h"
#include "giii/json.h"
#include "giii/storage/backup.h"
#include "giii/usb/msc.h"
#include "giii/usb/server.h"

#define PROMPT_US (60LL * 1000 * 1000)
#define XFER_IDLE_US (30LL * 1000 * 1000)
#define MAX_DEV_MINUTES 60
#define LOG_FRAMES_PER_TICK 4
#define REQ_TOKENS 32

/* --- small JSON writer ------------------------------------------------------------------ */

typedef struct {
    char *p;
    size_t cap, len;
    bool overflow;
    bool first;
} jw_t;

static void jw_raw(jw_t *w, const char *s, size_t n)
{
    if (w->len + n >= w->cap) {
        w->overflow = true;
        return;
    }
    memcpy(w->p + w->len, s, n);
    w->len += n;
    w->p[w->len] = '\0';
}

static void jw_fmt(jw_t *w, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void jw_fmt(jw_t *w, const char *fmt, ...)
{
    char tmp[48];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof(tmp)) {
        w->overflow = true;
        return;
    }
    jw_raw(w, tmp, (size_t)n);
}

static void jw_open(jw_t *w, char *buf, size_t cap)
{
    w->p = buf;
    w->cap = cap;
    w->len = 0;
    w->overflow = false;
    w->first = true;
    buf[0] = '\0';
    jw_raw(w, "{", 1);
}

static void jw_key(jw_t *w, const char *k)
{
    if (!w->first) {
        jw_raw(w, ",", 1);
    }
    w->first = false;
    jw_raw(w, "\"", 1);
    jw_raw(w, k, strlen(k));
    jw_raw(w, "\":", 2);
}

static void jw_strval(jw_t *w, const char *v)
{
    jw_raw(w, "\"", 1);
    for (const unsigned char *c = (const unsigned char *)v; *c; c++) {
        if (*c == '"' || *c == '\\') {
            char e[2] = {'\\', (char)*c};
            jw_raw(w, e, 2);
        } else if (*c < 0x20) {
            jw_fmt(w, "\\u%04x", *c);
        } else {
            jw_raw(w, (const char *)c, 1);
        }
    }
    jw_raw(w, "\"", 1);
}

static void jw_str(jw_t *w, const char *k, const char *v)
{
    jw_key(w, k);
    jw_strval(w, v);
}

static void jw_u64(jw_t *w, const char *k, uint64_t v)
{
    jw_key(w, k);
    jw_fmt(w, "%llu", (unsigned long long)v);
}

static void jw_i64(jw_t *w, const char *k, int64_t v)
{
    jw_key(w, k);
    jw_fmt(w, "%lld", (long long)v);
}

static void jw_bool(jw_t *w, const char *k, bool v)
{
    jw_key(w, k);
    jw_raw(w, v ? "true" : "false", v ? 4 : 5);
}

static void jw_hex(jw_t *w, const char *k, const uint8_t *b, size_t n)
{
    jw_key(w, k);
    jw_raw(w, "\"", 1);
    for (size_t i = 0; i < n; i++) {
        jw_fmt(w, "%02x", b[i]);
    }
    jw_raw(w, "\"", 1);
}

static void jw_close(jw_t *w)
{
    jw_raw(w, "}", 1);
}

/* --- request parsing --------------------------------------------------------------------- */

typedef struct {
    giii_json_t j;
    giii_json_tok_t toks[REQ_TOKENS];
} req_t;

static giii_err_t req_parse(req_t *r, const uint8_t *p, size_t n)
{
    if (n == 0) {
        p = (const uint8_t *)"{}";
        n = 2;
    }
    giii_err_t err = giii_json_parse(&r->j, (const char *)p, n, r->toks, REQ_TOKENS, 4);
    if (err == GIII_OK && r->toks[0].type != GIII_JSON_OBJECT) {
        err = GIII_ERR_INVALID_ARG;
    }
    return err;
}

static bool req_u32(const req_t *r, const char *k, uint32_t *out)
{
    int t = giii_json_find(&r->j, 0, k);
    return t >= 0 && giii_json_u32(&r->j, t, out) == GIII_OK;
}

static bool req_bool(const req_t *r, const char *k, bool dflt)
{
    int t = giii_json_find(&r->j, 0, k);
    bool v = dflt;
    if (t >= 0 && giii_json_bool(&r->j, t, &v) != GIII_OK) {
        v = dflt;
    }
    return v;
}

static bool req_str(const req_t *r, const char *k, char *out, size_t cap)
{
    int t = giii_json_find(&r->j, 0, k);
    return t >= 0 && r->j.toks[t].type == GIII_JSON_STRING &&
           giii_json_str(&r->j, t, out, cap) == GIII_OK;
}

static bool hex32(const char *s, uint8_t out[32])
{
    if (strlen(s) != 64) {
        return false;
    }
    for (int i = 0; i < 32; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            char c = s[i * 2 + k];
            unsigned d;
            if (c >= '0' && c <= '9') {
                d = (unsigned)(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                d = (unsigned)(c - 'a' + 10);
            } else {
                return false;
            }
            v = v * 16 + d;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

/* --- output ------------------------------------------------------------------------------- */

static void send(giii_usb_server_t *s, uint8_t kind, uint16_t id, uint16_t cmd, const void *p,
                 size_t n)
{
    size_t len = giii_usbp_encode(s->out, GIII_USBP_FRAME_MAX, kind, id, cmd, p, n);
    if (len > 0 && s->cfg.write != NULL) {
        (void)s->cfg.write(s->cfg.ctx, s->out, len);
    }
}

static giii_usb_dedup_t *dedup_find(giii_usb_server_t *s, uint16_t id, uint16_t cmd)
{
    for (int i = 0; i < GIII_USB_DEDUP; i++) {
        if (s->dedup[i].cmd == cmd && s->dedup[i].id == id &&
            (s->dedup[i].pending || s->dedup[i].len > 0)) {
            return &s->dedup[i];
        }
    }
    return NULL;
}

static void respond(giii_usb_server_t *s, uint16_t id, uint16_t cmd, const char *json)
{
    size_t n = strlen(json);
    giii_usb_dedup_t *d = dedup_find(s, id, cmd);
    if (d != NULL) {
        d->pending = false;
        if (n <= sizeof(d->resp)) {
            memcpy(d->resp, json, n);
            d->len = (uint16_t)n;
        } else {
            d->len = 0; /* too long to replay; such answers are idempotent reads */
        }
    }
    send(s, GIII_USBP_RESP, id, cmd, json, n);
}

static void respond_err(giii_usb_server_t *s, uint16_t id, uint16_t cmd, giii_err_t err,
                        const char *fmt, ...) __attribute__((format(printf, 5, 6)));
static void respond_err(giii_usb_server_t *s, uint16_t id, uint16_t cmd, giii_err_t err,
                        const char *fmt, ...)
{
    char why[200];
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(why, sizeof(why), fmt, ap);
    va_end(ap);
    char buf[300];
    jw_t w;
    jw_open(&w, buf, sizeof(buf));
    jw_bool(&w, "ok", false);
    jw_str(&w, "err", giii_err_name(err));
    jw_str(&w, "why", why);
    jw_close(&w);
    s->refused++;
    respond(s, id, cmd, buf);
}

static void respond_ok(giii_usb_server_t *s, uint16_t id, uint16_t cmd)
{
    respond(s, id, cmd, "{\"ok\":true}");
}

static void notify(giii_usb_server_t *s, const char *op)
{
    if (op != NULL) {
        (void)snprintf(s->op, sizeof(s->op), "%s", op);
    }
    if (s->cfg.state != NULL) {
        s->cfg.state(s->cfg.ctx, s->link, s->op);
    }
    if (s->link >= GIII_USB_LINK_HELLO) {
        char buf[128];
        jw_t w;
        jw_open(&w, buf, sizeof(buf));
        jw_str(&w, "link", giii_usb_link_name(s->link));
        jw_str(&w, "op", s->op);
        jw_close(&w);
        send(s, GIII_USBP_EVT, 0, GIII_USBE_STATE, buf, w.len);
    }
}

const char *giii_usb_link_name(uint8_t link)
{
    switch (link) {
    case GIII_USB_LINK_HELLO:
        return "hello";
    case GIII_USB_LINK_PAIRED:
        return "paired";
    case GIII_USB_LINK_DEV:
        return "dev";
    default:
        return "charge";
    }
}

/* --- transfers ---------------------------------------------------------------------------- */

static const giii_fs_t *fs_of(const giii_usb_server_t *s)
{
    return s->cfg.pm->fs;
}

static void xfer_free(giii_usb_server_t *s, giii_usb_xfer_t *x, bool remove)
{
    if (!x->used) {
        return;
    }
    if (x->os && !x->done && s->cfg.os_abort != NULL) {
        s->cfg.os_abort(s->cfg.ctx);
    }
    const giii_fs_t *fs = fs_of(s);
    if (x->fd >= 0) {
        (void)fs->close(fs->ctx, x->fd);
    }
    if (remove && x->path[0]) {
        (void)fs->unlink(fs->ctx, x->path);
    }
    free(x->sha);
    memset(x, 0, sizeof(*x));
    x->fd = -1;
}

static giii_usb_xfer_t *xfer_find(giii_usb_server_t *s, uint32_t id)
{
    for (int i = 0; i < GIII_USB_MAX_XFERS; i++) {
        if (s->xfers[i].used && s->xfers[i].id == id) {
            return &s->xfers[i];
        }
    }
    return NULL;
}

static giii_usb_xfer_t *xfer_new(giii_usb_server_t *s, bool upload)
{
    for (int i = 0; i < GIII_USB_MAX_XFERS; i++) {
        giii_usb_xfer_t *x = &s->xfers[i];
        if (!x->used) {
            memset(x, 0, sizeof(*x));
            x->used = true;
            x->upload = upload;
            x->fd = -1;
            x->id = ++s->next_xfer;
            if (x->id == 0) {
                x->id = ++s->next_xfer;
            }
            x->last_us = s->now_us;
            return x;
        }
    }
    return NULL;
}

static void reset_session(giii_usb_server_t *s);

static uint16_t chunk_size(const giii_usb_server_t *s)
{
    return (uint16_t)(s->max_payload - 4);
}

/* --- prompts ------------------------------------------------------------------------------- */

static void withdraw(giii_usb_server_t *s)
{
    if (s->pending.active) {
        s->pending.active = false;
        if (s->cfg.confirm_withdrawn != NULL) {
            s->cfg.confirm_withdrawn(s->cfg.ctx, s->pending.token);
        }
    }
}

static void ask(giii_usb_server_t *s, const giii_usb_pending_t *p, const char *subject,
                const char *detail)
{
    if (s->pending.active) {
        respond_err(s, p->req, p->cmd, GIII_ERR_BUSY,
                    "another request is waiting for an answer on the device");
        return;
    }
    if (s->cfg.confirm == NULL) {
        respond_err(s, p->req, p->cmd, GIII_ERR_DENIED, "this device cannot show a prompt");
        return;
    }
    s->pending = *p;
    s->pending.active = true;
    s->pending.token = ++s->next_token;
    s->pending.deadline_us = s->now_us + PROMPT_US;
    giii_usb_confirm_t c = {.ask = p->ask, .token = s->pending.token};
    (void)snprintf(c.subject, sizeof(c.subject), "%s", subject);
    (void)snprintf(c.detail, sizeof(c.detail), "%s", detail);
    char buf[64];
    (void)snprintf(buf, sizeof(buf), "{\"req\":%u,\"awaiting\":\"device\"}", p->req);
    send(s, GIII_USBP_EVT, p->req, GIII_USBE_PENDING, buf, strlen(buf));
    notify(s, "waiting for the owner");
    s->cfg.confirm(s->cfg.ctx, &c);
}

/* --- command handlers ---------------------------------------------------------------------- */

static bool need(giii_usb_server_t *s, uint16_t id, uint16_t cmd, uint8_t link)
{
    if (s->link >= link) {
        return true;
    }
    respond_err(s, id, cmd, GIII_ERR_DENIED, "%s",
                link == GIII_USB_LINK_DEV ? "needs a developer session (approve it on the device)"
                : link == GIII_USB_LINK_PAIRED ? "this PC is not paired: approve it on the device"
                                               : "say HELLO first");
    return false;
}

static bool volume_free(giii_usb_server_t *s, uint16_t id, uint16_t cmd)
{
    char why[96] = "";
    if (s->cfg.volume_busy != NULL && s->cfg.volume_busy(s->cfg.ctx, why, sizeof(why))) {
        respond_err(s, id, cmd, GIII_ERR_BUSY, "%s", why[0] ? why : "storage is exported over USB");
        return false;
    }
    return true;
}

static void cmd_hello(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    uint32_t lo = 1, hi = 1, maxp = GIII_USBP_MAX_PAYLOAD;
    int t = giii_json_find(&r->j, 0, "proto");
    if (t >= 0 && r->j.toks[t].type == GIII_JSON_ARRAY && r->j.toks[t].count == 2) {
        (void)giii_json_u32(&r->j, giii_json_index(&r->j, t, 0), &lo);
        (void)giii_json_u32(&r->j, giii_json_index(&r->j, t, 1), &hi);
    }
    (void)req_u32(r, "max_payload", &maxp);
    uint32_t v = hi < GIII_USB_PROTO_MAX ? hi : GIII_USB_PROTO_MAX;
    if (lo > hi || v < lo || v < GIII_USB_PROTO_MIN) {
        char buf[96];
        (void)snprintf(buf, sizeof(buf),
                       "{\"ok\":false,\"err\":\"GIII_ERR_INCOMPATIBLE\",\"supported\":[%d,%d]}",
                       GIII_USB_PROTO_MIN, GIII_USB_PROTO_MAX);
        respond(s, id, GIII_USBC_HELLO, buf);
        return;
    }
    /* A new HELLO is a new companion: it has to pair again. */
    reset_session(s);
    uint32_t cap = s->cfg.max_payload;
    s->max_payload =
        (uint16_t)(maxp < cap ? (maxp < GIII_USBP_MIN_PAYLOAD ? GIII_USBP_MIN_PAYLOAD : maxp)
                              : cap);
    s->proto = (uint8_t)v;
    s->link = GIII_USB_LINK_HELLO;
    char buf[160];
    jw_t w;
    jw_open(&w, buf, sizeof(buf));
    jw_bool(&w, "ok", true);
    jw_u64(&w, "proto", v);
    jw_u64(&w, "max_payload", s->max_payload);
    jw_str(&w, "link", "hello");
    jw_close(&w);
    respond(s, id, GIII_USBC_HELLO, buf);
    notify(s, "connected");
}

static void jw_sdk_features(jw_t *w)
{
    jw_key(w, "sdk_feature_revisions");
    jw_raw(w, "{", 1);
    bool outer_first = w->first;
    w->first = true;
#define GIII_FEATURE_REVISION(name, maturity, revision) jw_u64(w, name, revision);
#include "../../../sdk/abi/feature_revisions.inc"
#undef GIII_FEATURE_REVISION
    jw_raw(w, "}", 1);
    w->first = outer_first;
}

static void cmd_info(giii_usb_server_t *s, uint16_t id)
{
    giii_usb_devinfo_t di = {.name = "GiiiCon"};
    if (s->cfg.devinfo != NULL) {
        s->cfg.devinfo(s->cfg.ctx, &di);
    }
    char buf[2048];
    jw_t w;
    jw_open(&w, buf, sizeof(buf));
    jw_bool(&w, "ok", true);
    jw_str(&w, "name", di.name);
    jw_u64(&w, "proto", s->proto);
    jw_str(&w, "link", giii_usb_link_name(s->link));
    if (s->link >= GIII_USB_LINK_PAIRED) { /* nothing about the owner's data before pairing */
        jw_str(&w, "os", di.os_version);
        jw_str(&w, "board", di.board);
        jw_u64(&w, "sdk", di.sdk);
        jw_sdk_features(&w);
        jw_u64(&w, "security", di.security_version);
        jw_bool(&w, "safe_mode", di.safe_mode);
        if (di.update[0] != '\0') {
            jw_str(&w, "update", di.update);
        }
        uint64_t fr = 0, tot = 0;
        const giii_fs_t *fs = fs_of(s);
        if (fs->space != NULL && fs->space(fs->ctx, &fr, &tot) == GIII_OK) {
            jw_u64(&w, "free", fr);
            jw_u64(&w, "total", tot);
        }
        jw_u64(&w, "max_payload", s->max_payload);
        if (s->link == GIII_USB_LINK_DEV) {
            jw_i64(&w, "dev_left_s", (s->dev_until_us - s->now_us) / 1000000);
            jw_bool(&w, "dev_native", s->dev_native);
        }
        char why[96] = "";
        bool busy = s->cfg.volume_busy != NULL && s->cfg.volume_busy(s->cfg.ctx, why, sizeof(why));
        jw_bool(&w, "volume_busy", busy);
    }
    jw_close(&w);
    if (w.overflow || w.len > s->max_payload) {
        /* Keep compatibility metadata reachable even with a 512-byte companion.
         * Escaped diagnostic/name strings are optional and can be much larger. */
        jw_open(&w, buf, sizeof(buf));
        jw_bool(&w, "ok", true);
        jw_str(&w, "link", giii_usb_link_name(s->link));
        jw_bool(&w, "compact", true);
        jw_u64(&w, "max_payload", s->max_payload);
        if (s->link >= GIII_USB_LINK_PAIRED) {
            jw_u64(&w, "sdk", di.sdk);
            jw_sdk_features(&w);
            uint64_t fr = 0, tot = 0;
            const giii_fs_t *fs = fs_of(s);
            if (fs->space != NULL && fs->space(fs->ctx, &fr, &tot) == GIII_OK) {
                jw_u64(&w, "free", fr);
                jw_u64(&w, "total", tot);
            }
        }
        jw_close(&w);
        if (w.overflow || w.len > s->max_payload) {
            respond(s, id, GIII_USBC_INFO,
                    "{\"ok\":false,\"err\":\"GIII_ERR_OVERFLOW\",\"why\":\"INFO exceeds negotiated "
                    "payload\"}");
            return;
        }
    }
    respond(s, id, GIII_USBC_INFO, buf);
}

static const char *origin_name(uint8_t o)
{
    switch (o) {
    case GIII_ORIGIN_OFFICIAL:
        return "official";
    case GIII_ORIGIN_SIGNED_USB:
        return "signed";
    case GIII_ORIGIN_LOCAL:
        return "local";
    case GIII_ORIGIN_DEV_PROJECT:
        return "dev";
    default:
        return "?";
    }
}

static void cmd_list(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    uint32_t from = 0;
    (void)req_u32(r, "from", &from);
    size_t cap = (size_t)s->max_payload + 1;
    char *buf = malloc(cap);
    if (buf == NULL) {
        respond_err(s, id, GIII_USBC_LIST, GIII_ERR_NO_MEM, "no memory");
        return;
    }
    jw_t w;
    jw_open(&w, buf, cap - 40); /* room for the tail */
    jw_bool(&w, "ok", true);
    jw_key(&w, "packages");
    jw_raw(&w, "[", 1);
    uint32_t i = from;
    bool first = true;
    const giii_pkgdb_t *db = s->cfg.pm->db;
    for (; db != NULL && i < GIII_PKGDB_MAX; i++) {
        const giii_pkgrec_t *rec = &db->recs[i];
        if (!rec->used) {
            continue;
        }
        size_t mark = w.len;
        char item[256];
        jw_t e;
        jw_open(&e, item, sizeof(item));
        jw_str(&e, "id", rec->id);
        jw_str(&e, "version", rec->version);
        jw_str(&e, "type", giii_pkg_type_name((giii_pkg_type_t)rec->type));
        jw_str(&e, "origin", origin_name(rec->origin));
        jw_str(&e, "key", rec->key);
        jw_bool(&e, "rollback", rec->prev_dir[0] != '\0');
        jw_close(&e);
        if (!first) {
            jw_raw(&w, ",", 1);
        }
        jw_raw(&w, item, e.len);
        if (w.overflow) {
            w.len = mark;
            w.p[mark] = '\0';
            w.overflow = false;
            break;
        }
        first = false;
    }
    w.cap = cap;
    jw_raw(&w, "]", 1);
    jw_key(&w, "next");
    if (i < GIII_PKGDB_MAX) {
        jw_fmt(&w, "%u", (unsigned)i);
    } else {
        jw_raw(&w, "null", 4);
    }
    jw_close(&w);
    respond(s, id, GIII_USBC_LIST, buf);
    free(buf);
}

static void cmd_upload(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    uint32_t size = 0;
    char hex[72];
    giii_usb_xfer_t tmp = {0};
    if (!req_u32(r, "size", &size) || size == 0 || !req_str(r, "sha256", hex, sizeof(hex)) ||
        !hex32(hex, tmp.want_sha)) {
        respond_err(s, id, GIII_USBC_UPLOAD, GIII_ERR_INVALID_ARG,
                    "size (bytes) and sha256 (64 lowercase hex) are required");
        return;
    }
    if (size > s->cfg.max_upload) {
        respond_err(s, id, GIII_USBC_UPLOAD, GIII_ERR_NO_SPACE, "%u bytes is over the %u limit",
                    (unsigned)size, (unsigned)s->cfg.max_upload);
        return;
    }
    const giii_fs_t *fs = fs_of(s);
    uint64_t fr = 0, tot = 0;
    if (fs->space != NULL && fs->space(fs->ctx, &fr, &tot) == GIII_OK &&
        fr < (uint64_t)size * 2 + (uint64_t)64 * 1024) { /* the archive plus its extracted copy */
        respond_err(s, id, GIII_USBC_UPLOAD, GIII_ERR_NO_SPACE,
                    "needs about %u KB free, %u KB available", (unsigned)(size / 512 + 64),
                    (unsigned)(fr / 1024));
        return;
    }
    giii_usb_xfer_t *x = xfer_new(s, true);
    if (x == NULL) {
        respond_err(s, id, GIII_USBC_UPLOAD, GIII_ERR_BUSY, "too many open transfers");
        return;
    }
    memcpy(x->want_sha, tmp.want_sha, sizeof(x->want_sha));
    x->size = size;
    x->sha = malloc(sizeof(giii_sha256_t));
    (void)giii_fs_mkdirs(fs, s->cfg.staging);
    (void)snprintf(x->path, sizeof(x->path), "%s/usb-%u.part", s->cfg.staging, x->id);
    x->fd = x->sha != NULL
                ? fs->open(fs->ctx, x->path, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE)
                : GIII_ERR_NO_MEM;
    if (x->fd < 0) {
        giii_err_t e = (giii_err_t)x->fd;
        x->fd = -1;
        xfer_free(s, x, true);
        respond_err(s, id, GIII_USBC_UPLOAD, e, "cannot create the staging file");
        return;
    }
    giii_sha256_init(x->sha);
    char buf[96];
    (void)snprintf(buf, sizeof(buf), "{\"ok\":true,\"xfer\":%u,\"chunk\":%u}", x->id,
                   chunk_size(s));
    respond(s, id, GIII_USBC_UPLOAD, buf);
    notify(s, "receiving");
}

/* --- OS updates (#28) ------------------------------------------------------------------------ */

static void os_data(giii_usb_server_t *s, const giii_usbp_frame_t *f, giii_usb_xfer_t *x)
{
    if (f->len < 4) {
        respond_err(s, f->id, GIII_USBC_DATA, GIII_ERR_INVALID_ARG, "chunk without offset");
        return;
    }
    uint32_t off = giii_usbp_get32(f->payload);
    uint32_t n = f->len - 4u;
    x->last_us = s->now_us;
    char why[160] = "";
    if (off == x->next && !x->done && n > 0) {
        if ((uint64_t)off + n > x->size) {
            respond_err(s, f->id, GIII_USBC_DATA, GIII_ERR_OVERFLOW,
                        "chunk past the declared size");
            return;
        }
        giii_err_t e = s->cfg.os_write(s->cfg.ctx, f->payload + 4, n, why, sizeof(why));
        if (e != GIII_OK) {
            xfer_free(s, x, false);
            respond_err(s, f->id, GIII_USBC_DATA, e, "%s; the OS did not change", why);
            notify(s, "OS update refused");
            return;
        }
        giii_sha256_update(x->sha, f->payload + 4, n);
        x->next += n;
        if (x->next == x->size) {
            giii_sha256_final(x->sha, x->got_sha);
            if (memcmp(x->got_sha, x->want_sha, 32) != 0) {
                xfer_free(s, x, false);
                respond_err(s, f->id, GIII_USBC_DATA, GIII_ERR_CORRUPT,
                            "SHA-256 does not match; the OS did not change");
                return;
            }
            e = s->cfg.os_finish(s->cfg.ctx, why, sizeof(why));
            x->done = true; /* finished or refused: nothing left to abort */
            if (e != GIII_OK) {
                xfer_free(s, x, false);
                respond_err(s, f->id, GIII_USBC_DATA, e, "%s; the OS did not change", why);
                notify(s, "OS update refused");
                return;
            }
            xfer_free(s, x, false);
            char buf[96];
            (void)snprintf(buf, sizeof(buf),
                           "{\"ok\":true,\"next\":%u,\"done\":true,\"restart\":true}",
                           (unsigned)(off + n));
            send(s, GIII_USBP_RESP, f->id, GIII_USBC_DATA, buf, strlen(buf));
            notify(s, "OS written: restarting");
            return;
        }
    }
    char buf[64];
    (void)snprintf(buf, sizeof(buf), "{\"ok\":true,\"next\":%u,\"done\":false}", (unsigned)x->next);
    send(s, GIII_USBP_RESP, f->id, GIII_USBC_DATA, buf, strlen(buf));
}

static void do_os_update(giii_usb_server_t *s, const giii_usb_pending_t *p)
{
    char why[160] = "";
    giii_usb_xfer_t *x = xfer_new(s, true);
    if (x == NULL) {
        respond_err(s, p->req, GIII_USBC_OS_UPDATE, GIII_ERR_BUSY, "too many open transfers");
        return;
    }
    x->os = true;
    x->size = p->size;
    memcpy(x->want_sha, p->sha, 32);
    x->sha = malloc(sizeof(giii_sha256_t));
    giii_err_t e = x->sha != NULL ? s->cfg.os_begin(s->cfg.ctx, why, sizeof(why)) : GIII_ERR_NO_MEM;
    if (e != GIII_OK) {
        x->done = true; /* nothing began */
        xfer_free(s, x, false);
        respond_err(s, p->req, GIII_USBC_OS_UPDATE, e, "%s", why[0] ? why : "cannot start");
        return;
    }
    giii_sha256_init(x->sha);
    char buf[96];
    (void)snprintf(buf, sizeof(buf), "{\"ok\":true,\"xfer\":%u,\"chunk\":%u}", x->id,
                   chunk_size(s));
    respond(s, p->req, GIII_USBC_OS_UPDATE, buf);
    notify(s, "receiving the OS");
}

static void cmd_os_update(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    if (s->cfg.os_check == NULL) {
        respond_err(s, id, GIII_USBC_OS_UPDATE, GIII_ERR_UNSUPPORTED,
                    "this device does not take OS updates over USB");
        return;
    }
    giii_usb_pending_t p = {.req = id, .cmd = GIII_USBC_OS_UPDATE, .ask = GIII_USB_ASK_OS_UPDATE};
    char hex[72];
    char *hhex = malloc((size_t)GIII_USB_OS_HEADER * 2 + 2);
    uint8_t *head = malloc(GIII_USB_OS_HEADER);
    bool ok = hhex != NULL && head != NULL && req_u32(r, "size", &p.size) && p.size > 0 &&
              req_str(r, "sha256", hex, sizeof(hex)) && hex32(hex, p.sha) &&
              req_str(r, "header", hhex, (size_t)GIII_USB_OS_HEADER * 2 + 2) &&
              strlen(hhex) == (size_t)GIII_USB_OS_HEADER * 2;
    for (size_t i = 0; ok && i < GIII_USB_OS_HEADER; i++) {
        unsigned v = 0;
        ok = sscanf(hhex + 2 * i, "%2x", &v) == 1;
        head[i] = (uint8_t)v;
    }
    if (!ok) {
        respond_err(s, id, GIII_USBC_OS_UPDATE, GIII_ERR_INVALID_ARG,
                    "size, sha256 and header (the image's first %u bytes, hex) are required",
                    (unsigned)GIII_USB_OS_HEADER);
    } else {
        char detail[160] = "";
        giii_err_t e =
            s->cfg.os_check(s->cfg.ctx, head, GIII_USB_OS_HEADER, detail, sizeof(detail));
        if (e != GIII_OK) {
            respond_err(s, id, GIII_USBC_OS_UPDATE, e, "%s", detail);
            notify(s, "OS update refused");
        } else {
            ask(s, &p, "GiiiCon OS", detail);
        }
    }
    free(hhex);
    free(head);
}

static void do_os_key(giii_usb_server_t *s, const giii_usb_pending_t *p)
{
    char why[160] = "";
    giii_err_t e = s->cfg.os_key(s->cfg.ctx, p->sha, p->replace, why, sizeof(why));
    if (e != GIII_OK) {
        respond_err(s, p->req, GIII_USBC_OS_KEY, e, "%s", why);
    } else {
        respond_ok(s, p->req, GIII_USBC_OS_KEY);
    }
}

static void cmd_os_key(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    char hex[72];
    giii_usb_pending_t p = {.req = id, .cmd = GIII_USBC_OS_KEY, .ask = GIII_USB_ASK_OS_KEY};
    if (s->cfg.os_key == NULL) {
        respond_err(s, id, GIII_USBC_OS_KEY, GIII_ERR_UNSUPPORTED, "no owner OS keys here");
        return;
    }
    if (!req_str(r, "pub", hex, sizeof(hex)) || !hex32(hex, p.sha)) {
        respond_err(s, id, GIII_USBC_OS_KEY, GIII_ERR_INVALID_ARG,
                    "pub (the Ed25519 public key, 64 lowercase hex) is required");
        return;
    }
    p.replace = req_bool(r, "revoke", false);
    uint8_t h[32];
    giii_sha256(p.sha, 32, h);
    char kid[17], detail[160];
    giii_hex(h, 8, kid);
    (void)snprintf(detail, sizeof(detail),
                   p.replace ? "stop trusting OS images signed with key %s"
                             : "trust OS images signed with key %s, like official ones: whoever "
                               "holds it can replace this device's OS",
                   kid);
    ask(s, &p, "OS signing key", detail);
}

/* --- settings export (#24) ---------------------------------------------------------------- */

static void do_settings_export(giii_usb_server_t *s, const giii_usb_pending_t *p)
{
    size_t cap = (size_t)s->max_payload;
    char *buf = malloc(cap);
    char *json = malloc(cap);
    size_t n = buf != NULL && json != NULL ? s->cfg.settings_export(s->cfg.ctx, json, cap - 32) : 0;
    if (n == 0) {
        respond_err(s, p->req, GIII_USBC_SETTINGS_EXPORT, GIII_ERR_NO_SPACE,
                    "the settings do not fit one answer");
    } else {
        int w = snprintf(buf, cap, "{\"ok\":true,\"profile\":%.*s}", (int)n, json);
        if (w > 0 && (size_t)w < cap) {
            send(s, GIII_USBP_RESP, p->req, GIII_USBC_SETTINGS_EXPORT, buf, (size_t)w);
            notify(s, "settings sent");
        }
    }
    free(buf);
    free(json);
}

static void cmd_settings_export(giii_usb_server_t *s, uint16_t id)
{
    if (s->cfg.settings_export == NULL) {
        respond_err(s, id, GIII_USBC_SETTINGS_EXPORT, GIII_ERR_UNSUPPORTED, "no settings export");
        return;
    }
    giii_usb_pending_t p = {
        .req = id, .cmd = GIII_USBC_SETTINGS_EXPORT, .ask = GIII_USB_ASK_SETTINGS_EXPORT};
    ask(s, &p, "settings",
        "send this device's portable settings to the PC (no passwords, keys or device ids)");
}

static void on_data(giii_usb_server_t *s, const giii_usbp_frame_t *f)
{
    if (!need(s, f->id, GIII_USBC_DATA, GIII_USB_LINK_PAIRED)) {
        return;
    }
    giii_usb_xfer_t *x = xfer_find(s, f->cmd);
    if (x == NULL || !x->upload) {
        respond_err(s, f->id, GIII_USBC_DATA, GIII_ERR_STALE_HANDLE, "no such upload");
        return;
    }
    if (x->os) {
        os_data(s, f, x);
        return;
    }
    if (!volume_free(s, f->id, GIII_USBC_DATA)) {
        return;
    }
    if (f->len < 4) {
        respond_err(s, f->id, GIII_USBC_DATA, GIII_ERR_INVALID_ARG, "chunk without offset");
        return;
    }
    uint32_t off = giii_usbp_get32(f->payload);
    uint32_t n = f->len - 4u;
    x->last_us = s->now_us;
    if (off == x->next && !x->done && n > 0) {
        if ((uint64_t)off + n > x->size) {
            respond_err(s, f->id, GIII_USBC_DATA, GIII_ERR_OVERFLOW,
                        "chunk past the declared size");
            return;
        }
        const giii_fs_t *fs = fs_of(s);
        giii_err_t e = giii_fs_write_all(fs, x->fd, f->payload + 4, n);
        if (e != GIII_OK) {
            xfer_free(s, x, true);
            respond_err(s, f->id, GIII_USBC_DATA, e, "write failed; transfer aborted");
            return;
        }
        giii_sha256_update(x->sha, f->payload + 4, n);
        x->next += n;
        if (x->next == x->size) {
            giii_sha256_final(x->sha, x->got_sha);
            (void)fs->sync(fs->ctx, x->fd);
            (void)fs->close(fs->ctx, x->fd);
            x->fd = -1;
            if (memcmp(x->got_sha, x->want_sha, 32) != 0) {
                xfer_free(s, x, true);
                respond_err(s, f->id, GIII_USBC_DATA, GIII_ERR_CORRUPT,
                            "SHA-256 does not match; transfer discarded");
                return;
            }
            char done[64];
            (void)snprintf(done, sizeof(done), "%s/usb-%u.bin", s->cfg.staging, x->id);
            if (fs->rename(fs->ctx, x->path, done) != GIII_OK) {
                xfer_free(s, x, true);
                respond_err(s, f->id, GIII_USBC_DATA, GIII_ERR_IO, "cannot finish the file");
                return;
            }
            (void)snprintf(x->path, sizeof(x->path), "%s", done);
            x->done = true;
            notify(s, "received");
        }
    }
    char buf[64];
    (void)snprintf(buf, sizeof(buf), "{\"ok\":true,\"next\":%u,\"done\":%s}", (unsigned)x->next,
                   x->done ? "true" : "false");
    send(s, GIII_USBP_RESP, f->id, GIII_USBC_DATA, buf, strlen(buf));
}

static giii_usb_xfer_t *done_upload(giii_usb_server_t *s, uint16_t id, uint16_t cmd, const req_t *r)
{
    uint32_t xid = 0;
    giii_usb_xfer_t *x = req_u32(r, "xfer", &xid) ? xfer_find(s, xid) : NULL;
    if (x == NULL || !x->upload) {
        respond_err(s, id, cmd, GIII_ERR_STALE_HANDLE, "no such upload");
        return NULL;
    }
    if (!x->done) {
        respond_err(s, id, cmd, GIII_ERR_STATE, "upload incomplete (%u of %u bytes)",
                    (unsigned)x->next, (unsigned)x->size);
        return NULL;
    }
    return x;
}

static void do_install(giii_usb_server_t *s, const giii_usb_pending_t *p)
{
    giii_usb_xfer_t *x = xfer_find(s, p->xfer);
    if (x == NULL || !x->done) {
        respond_err(s, p->req, GIII_USBC_INSTALL, GIII_ERR_STALE_HANDLE, "upload is gone");
        return;
    }
    notify(s, "installing");
    giii_install_opts_t opts = {.origin = GIII_ORIGIN_LOCAL, .allow_publisher_change = p->replace};
    giii_install_result_t *res = calloc(1, sizeof(*res));
    if (res == NULL) {
        respond_err(s, p->req, GIII_USBC_INSTALL, GIII_ERR_NO_MEM, "no memory");
        return;
    }
    giii_err_t err = giii_pkgmgr_install(s->cfg.pm, x->path, &opts, res);
    if (err != GIII_OK) {
        respond_err(s, p->req, GIII_USBC_INSTALL, err, "%s", res->why);
        /* keep the upload: the companion may retry, e.g. with the publisher change approved */
    } else {
        char buf[200];
        jw_t w;
        jw_open(&w, buf, sizeof(buf));
        jw_bool(&w, "ok", true);
        jw_str(&w, "id", res->manifest.id);
        jw_str(&w, "version", res->manifest.version_str);
        jw_bool(&w, "updated", res->updated);
        jw_close(&w);
        xfer_free(s, x, true);
        respond(s, p->req, GIII_USBC_INSTALL, buf);
        if (s->cfg.installed != NULL) {
            s->cfg.installed(s->cfg.ctx, &res->manifest, p->native);
        }
    }
    free(res);
    notify(s, err == GIII_OK ? "installed" : "install failed");
}

static void cmd_install(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    giii_usb_xfer_t *x = done_upload(s, id, GIII_USBC_INSTALL, r);
    if (x == NULL) {
        return;
    }
    char why[160] = "";
    giii_pkg_t *pkg = calloc(1, sizeof(*pkg));
    giii_manifest_t *mf = calloc(1, sizeof(*mf));
    giii_err_t err = pkg != NULL && mf != NULL ? GIII_OK : GIII_ERR_NO_MEM;
    if (err == GIII_OK) {
        err = giii_pkg_open(pkg, fs_of(s), x->path, why, sizeof(why));
        if (err == GIII_OK) {
            err = giii_manifest_parse(pkg->manifest, pkg->manifest_len, mf, why, sizeof(why));
        }
    }
    if (err != GIII_OK) {
        respond_err(s, id, GIII_USBC_INSTALL, err, "not a valid package: %s", why);
    } else {
        giii_usb_pending_t p = {.req = id, .cmd = GIII_USBC_INSTALL, .xfer = x->id};
        p.replace = req_bool(r, "replace", false);
        p.native = giii_usb_is_native(mf);
        (void)snprintf(p.id, sizeof(p.id), "%s", mf->id);
        if (p.native) {
            p.ask =
                (s->link == GIII_USB_LINK_DEV && s->dev_native) ? 0 : GIII_USB_ASK_INSTALL_NATIVE;
        } else if (s->link == GIII_USB_LINK_DEV && !p.replace) {
            p.ask = 0;
        } else {
            p.ask = pkg->is_signed ? GIII_USB_ASK_INSTALL : GIII_USB_ASK_INSTALL_UNSIGNED;
        }
        char detail[200];
        (void)snprintf(detail, sizeof(detail), "%.40s %.20s (%s, %s%.48s)%s", mf->name_en,
                       mf->version_str, giii_pkg_type_name(mf->type),
                       pkg->is_signed ? "signed " : "unsigned", pkg->is_signed ? pkg->key_id : "",
                       p.replace ? "; replaces another publisher's package" : "");
        if (p.ask == 0) {
            do_install(s, &p);
        } else {
            ask(s, &p, mf->id, detail);
        }
    }
    if (pkg != NULL) {
        giii_pkg_close(pkg);
    }
    free(pkg);
    free(mf);
}

static bool installed(giii_usb_server_t *s, uint16_t id, uint16_t cmd, const req_t *r, char out[66])
{
    if (!req_str(r, "id", out, 66) || giii_pkgmgr_find(s->cfg.pm, out) == NULL) {
        respond_err(s, id, cmd, GIII_ERR_NOT_FOUND, "no such package");
        return false;
    }
    return true;
}

static void do_uninstall(giii_usb_server_t *s, const giii_usb_pending_t *p)
{
    char why[160] = "";
    notify(s, "removing");
    giii_err_t err = giii_pkgmgr_uninstall(s->cfg.pm, p->id, p->keep_data, why, sizeof(why));
    if (err != GIII_OK) {
        respond_err(s, p->req, GIII_USBC_UNINSTALL, err, "%s", why);
    } else {
        respond_ok(s, p->req, GIII_USBC_UNINSTALL);
    }
    notify(s, err == GIII_OK ? "removed" : "remove failed");
}

static void cmd_uninstall(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    giii_usb_pending_t p = {.req = id, .cmd = GIII_USBC_UNINSTALL};
    if (!installed(s, id, GIII_USBC_UNINSTALL, r, p.id)) {
        return;
    }
    p.keep_data = req_bool(r, "keep_data", false);
    if (s->link == GIII_USB_LINK_DEV) {
        do_uninstall(s, &p);
        return;
    }
    p.ask = GIII_USB_ASK_UNINSTALL;
    ask(s, &p, p.id, p.keep_data ? "remove the package, keep its data" : "remove package and data");
}

static void do_backup(giii_usb_server_t *s, const giii_usb_pending_t *p)
{
    const giii_fs_t *fs = fs_of(s);
    giii_manifest_t *mf = calloc(1, sizeof(*mf));
    giii_usb_xfer_t *x = mf != NULL ? xfer_new(s, false) : NULL;
    if (x == NULL) {
        free(mf);
        respond_err(s, p->req, GIII_USBC_BACKUP, GIII_ERR_BUSY, "too many open transfers");
        return;
    }
    notify(s, "exporting data");
    (void)giii_fs_mkdirs(fs, s->cfg.staging);
    (void)snprintf(x->path, sizeof(x->path), "%s/usb-%u.gbk", s->cfg.staging, x->id);
    giii_backup_info_t info = {0};
    giii_err_t err = giii_pkgmgr_manifest(s->cfg.pm, p->id, mf);
    if (err == GIII_OK) {
        err = giii_backup_create(fs, p->id, mf->publisher, x->path, &info);
    }
    free(mf);
    giii_fs_stat_t st = {0};
    if (err == GIII_OK) {
        err = fs->stat(fs->ctx, x->path, &st);
    }
    if (err == GIII_OK && st.size > UINT32_MAX) {
        err = GIII_ERR_OVERFLOW;
    }
    if (err == GIII_OK) {
        x->fd = fs->open(fs->ctx, x->path, GIII_FS_READ);
        err = x->fd < 0 ? (giii_err_t)x->fd : GIII_OK;
        if (x->fd < 0) {
            x->fd = -1;
        }
    }
    giii_sha256_t sha;
    giii_sha256_init(&sha);
    uint8_t chunk[256];
    for (uint64_t done = 0; err == GIII_OK && done < st.size;) {
        long n = fs->read(fs->ctx, x->fd, chunk, sizeof(chunk));
        if (n <= 0) {
            err = n < 0 ? (giii_err_t)n : GIII_ERR_IO;
            break;
        }
        giii_sha256_update(&sha, chunk, (size_t)n);
        done += (uint64_t)n;
    }
    if (err != GIII_OK) {
        xfer_free(s, x, true);
        respond_err(s, p->req, GIII_USBC_BACKUP, err, "backup failed");
        notify(s, "export failed");
        return;
    }
    giii_sha256_final(&sha, x->got_sha);
    x->size = (uint32_t)st.size;
    x->done = true;
    char buf[200];
    jw_t w;
    jw_open(&w, buf, sizeof(buf));
    jw_bool(&w, "ok", true);
    jw_u64(&w, "xfer", x->id);
    jw_u64(&w, "size", x->size);
    jw_u64(&w, "chunk", chunk_size(s));
    jw_u64(&w, "entries", info.entries);
    jw_hex(&w, "sha256", x->got_sha, 32);
    jw_close(&w);
    respond(s, p->req, GIII_USBC_BACKUP, buf);
    notify(s, "exported");
}

static void cmd_backup(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    giii_usb_pending_t p = {.req = id, .cmd = GIII_USBC_BACKUP};
    if (!installed(s, id, GIII_USBC_BACKUP, r, p.id)) {
        return;
    }
    if (s->link == GIII_USB_LINK_DEV) {
        do_backup(s, &p);
        return;
    }
    p.ask = GIII_USB_ASK_EXPORT;
    ask(s, &p, p.id, "copy this app's saved data to the PC");
}

static void cmd_read(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    uint32_t xid = 0, off = 0;
    giii_usb_xfer_t *x = req_u32(r, "xfer", &xid) ? xfer_find(s, xid) : NULL;
    if (x == NULL || x->upload || x->fd < 0) {
        respond_err(s, id, GIII_USBC_READ, GIII_ERR_STALE_HANDLE, "no such download");
        return;
    }
    if (!req_u32(r, "offset", &off) || off > x->size) {
        respond_err(s, id, GIII_USBC_READ, GIII_ERR_INVALID_ARG, "offset outside the file");
        return;
    }
    x->last_us = s->now_us;
    uint32_t n = x->size - off;
    if (n > chunk_size(s)) {
        n = chunk_size(s);
    }
    uint8_t *buf = malloc(4u + n);
    const giii_fs_t *fs = fs_of(s);
    giii_err_t err = buf != NULL ? fs->seek(fs->ctx, x->fd, off) : GIII_ERR_NO_MEM;
    if (err == GIII_OK) {
        err = giii_fs_read_all(fs, x->fd, buf + 4, n);
    }
    if (err != GIII_OK) {
        free(buf);
        respond_err(s, id, GIII_USBC_READ, err, "read failed");
        return;
    }
    giii_usbp_put32(buf, off);
    send(s, GIII_USBP_DATA, id, x->id, buf, 4u + n);
    free(buf);
}

static void do_restore(giii_usb_server_t *s, const giii_usb_pending_t *p)
{
    giii_usb_xfer_t *x = xfer_find(s, p->xfer);
    giii_manifest_t *mf = calloc(1, sizeof(*mf));
    giii_err_t err = x == NULL || !x->done ? GIII_ERR_STALE_HANDLE
                     : mf == NULL          ? GIII_ERR_NO_MEM
                                           : giii_pkgmgr_manifest(s->cfg.pm, p->id, mf);
    notify(s, "restoring data");
    giii_backup_info_t info = {0};
    if (err == GIII_OK) {
        err = giii_backup_restore(
            fs_of(s), x->path, p->id, mf->publisher,
            p->replace ? GIII_RESTORE_ALLOW_PUBLISHER_CHANGE : GIII_RESTORE_SAME_PUBLISHER, &info);
    }
    free(mf);
    if (err != GIII_OK) {
        respond_err(s, p->req, GIII_USBC_RESTORE, err,
                    err == GIII_ERR_DENIED ? "the backup was written by another publisher"
                                           : "restore failed; the app data was not changed");
    } else {
        xfer_free(s, x, true);
        char buf[96];
        (void)snprintf(buf, sizeof(buf), "{\"ok\":true,\"entries\":%u}", (unsigned)info.entries);
        respond(s, p->req, GIII_USBC_RESTORE, buf);
    }
    notify(s, err == GIII_OK ? "restored" : "restore failed");
}

static void cmd_restore(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    giii_usb_pending_t p = {.req = id, .cmd = GIII_USBC_RESTORE};
    if (!installed(s, id, GIII_USBC_RESTORE, r, p.id)) {
        return;
    }
    giii_usb_xfer_t *x = done_upload(s, id, GIII_USBC_RESTORE, r);
    if (x == NULL) {
        return;
    }
    p.xfer = x->id;
    p.replace = req_bool(r, "replace", false);
    if (s->link == GIII_USB_LINK_DEV && !p.replace) {
        do_restore(s, &p);
        return;
    }
    p.ask = GIII_USB_ASK_RESTORE;
    ask(s, &p, p.id,
        p.replace ? "replace this app's data with a backup from another publisher"
                  : "replace this app's data with the backup");
}

static void cmd_dev(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    giii_usb_pending_t p = {.req = id, .cmd = GIII_USBC_DEV, .minutes = 30};
    (void)req_u32(r, "minutes", &p.minutes);
    if (p.minutes == 0 || p.minutes > MAX_DEV_MINUTES) {
        respond_err(s, id, GIII_USBC_DEV, GIII_ERR_INVALID_ARG, "minutes: 1..%d", MAX_DEV_MINUTES);
        return;
    }
    p.native = req_bool(r, "native", false);
    p.ask = p.native ? GIII_USB_ASK_DEV_NATIVE : GIII_USB_ASK_DEV;
    char detail[160];
    (void)snprintf(detail, sizeof(detail),
                   "developer session for %u min: installs and removes without asking%s",
                   (unsigned)p.minutes, p.native ? ", including native code" : "");
    ask(s, &p, "developer session", detail);
}

static void cmd_run(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    char pkg[66];
    if (!installed(s, id, GIII_USBC_RUN, r, pkg)) {
        return;
    }
    char why[160] = "";
    giii_err_t err =
        s->cfg.run != NULL ? s->cfg.run(s->cfg.ctx, pkg, why, sizeof(why)) : GIII_ERR_UNSUPPORTED;
    if (err != GIII_OK) {
        respond_err(s, id, GIII_USBC_RUN, err, "%s", why[0] ? why : "cannot start the app");
    } else {
        respond_ok(s, id, GIII_USBC_RUN);
    }
}

static void cmd_cancel(giii_usb_server_t *s, uint16_t id, const req_t *r)
{
    uint32_t v = 0;
    if (req_u32(r, "req", &v) && s->pending.active && s->pending.req == v) {
        giii_usb_pending_t p = s->pending;
        withdraw(s);
        respond_err(s, p.req, p.cmd, GIII_ERR_CANCELLED, "cancelled from the PC");
        respond_ok(s, id, GIII_USBC_CANCEL);
        notify(s, "cancelled");
        return;
    }
    giii_usb_xfer_t *x = req_u32(r, "xfer", &v) ? xfer_find(s, v) : NULL;
    if (x != NULL && !(s->pending.active && s->pending.xfer == x->id)) {
        xfer_free(s, x, true);
        respond_ok(s, id, GIII_USBC_CANCEL);
        return;
    }
    respond_err(s, id, GIII_USBC_CANCEL, GIII_ERR_NOT_FOUND, "nothing to cancel");
}

static void execute(giii_usb_server_t *s, const giii_usb_pending_t *p)
{
    /* the volume may have been exported to the PC while the prompt was up */
    if ((p->cmd == GIII_USBC_INSTALL || p->cmd == GIII_USBC_UNINSTALL ||
         p->cmd == GIII_USBC_BACKUP || p->cmd == GIII_USBC_RESTORE) &&
        !volume_free(s, p->req, p->cmd)) {
        return;
    }
    switch (p->cmd) {
    case GIII_USBC_PAIR:
        s->link = GIII_USB_LINK_PAIRED;
        respond_ok(s, p->req, p->cmd);
        notify(s, "paired");
        break;
    case GIII_USBC_DEV:
        s->link = GIII_USB_LINK_DEV;
        s->dev_until_us = s->now_us + (int64_t)p->minutes * 60 * 1000000;
        s->dev_native = p->native;
        respond_ok(s, p->req, p->cmd);
        notify(s, "developer session");
        break;
    case GIII_USBC_INSTALL:
        do_install(s, p);
        break;
    case GIII_USBC_UNINSTALL:
        do_uninstall(s, p);
        break;
    case GIII_USBC_BACKUP:
        do_backup(s, p);
        break;
    case GIII_USBC_RESTORE:
        do_restore(s, p);
        break;
    case GIII_USBC_OS_UPDATE:
        do_os_update(s, p);
        break;
    case GIII_USBC_OS_KEY:
        do_os_key(s, p);
        break;
    case GIII_USBC_SETTINGS_EXPORT:
        do_settings_export(s, p);
        break;
    default:
        break;
    }
}

giii_err_t giii_usb_answer(giii_usb_server_t *s, uint32_t token, bool approved)
{
    if (!s->pending.active || s->pending.token != token) {
        return GIII_ERR_STALE_HANDLE;
    }
    giii_usb_pending_t p = s->pending;
    s->pending.active = false;
    if (!approved) {
        respond_err(s, p.req, p.cmd, GIII_ERR_DENIED, "declined on the device");
        notify(s, "declined");
        return GIII_OK;
    }
    execute(s, &p);
    return GIII_OK;
}

/* --- dispatch -------------------------------------------------------------------------------- */

static bool idempotent(uint16_t cmd)
{
    switch (cmd) {
    case GIII_USBC_PAIR:
    case GIII_USBC_DEV:
    case GIII_USBC_INSTALL:
    case GIII_USBC_UNINSTALL:
    case GIII_USBC_RUN:
    case GIII_USBC_BACKUP:
    case GIII_USBC_RESTORE:
    case GIII_USBC_UPLOAD:
    case GIII_USBC_OS_UPDATE:
    case GIII_USBC_OS_KEY:
        return false;
    default:
        return true;
    }
}

static void on_request(giii_usb_server_t *s, const giii_usbp_frame_t *f)
{
    s->requests++;
    if (!idempotent(f->cmd)) {
        giii_usb_dedup_t *d = dedup_find(s, f->id, f->cmd);
        if (d != NULL) { /* a retry: answer again, never run twice */
            if (d->pending) {
                char buf[64];
                (void)snprintf(buf, sizeof(buf), "{\"req\":%u,\"awaiting\":\"device\"}", f->id);
                send(s, GIII_USBP_EVT, f->id, GIII_USBE_PENDING, buf, strlen(buf));
            } else {
                send(s, GIII_USBP_RESP, f->id, f->cmd, d->resp, d->len);
            }
            return;
        }
    }
    if (f->cmd != GIII_USBC_HELLO && !need(s, f->id, f->cmd, GIII_USB_LINK_HELLO)) {
        return;
    }
    req_t *r = malloc(sizeof(*r));
    if (r == NULL) {
        respond_err(s, f->id, f->cmd, GIII_ERR_NO_MEM, "no memory");
        return;
    }
    if (req_parse(r, f->payload, f->len) != GIII_OK) {
        respond_err(s, f->id, f->cmd, GIII_ERR_INVALID_ARG, "payload is not a JSON object");
        free(r);
        return;
    }
    if (!idempotent(f->cmd)) {
        giii_usb_dedup_t *d = &s->dedup[s->dedup_next];
        s->dedup_next = (uint8_t)((s->dedup_next + 1) % GIII_USB_DEDUP);
        *d = (giii_usb_dedup_t){.id = f->id, .cmd = f->cmd, .pending = true};
    }
    uint16_t id = f->id;
    switch (f->cmd) {
    case GIII_USBC_PING:
        respond_ok(s, id, f->cmd);
        break;
    case GIII_USBC_HELLO:
        cmd_hello(s, id, r);
        break;
    case GIII_USBC_INFO:
        cmd_info(s, id);
        break;
    case GIII_USBC_BYE:
        respond_ok(s, id, f->cmd);
        reset_session(s);
        break;
    case GIII_USBC_PAIR: {
        if (s->link >= GIII_USB_LINK_PAIRED) {
            respond_ok(s, id, f->cmd);
            break;
        }
        char name[40] = "this PC";
        (void)req_str(r, "host", name, sizeof(name));
        giii_usb_pending_t p = {.req = id, .cmd = GIII_USBC_PAIR, .ask = GIII_USB_ASK_PAIR};
        ask(s, &p, name, "allow this PC to see and change apps on this device");
        break;
    }
    case GIII_USBC_CANCEL:
        cmd_cancel(s, id, r);
        break;
    default:
        if (!need(s, id, f->cmd, GIII_USB_LINK_PAIRED)) {
            break;
        }
        switch (f->cmd) {
        case GIII_USBC_DEV:
            cmd_dev(s, id, r);
            break;
        case GIII_USBC_LIST:
            cmd_list(s, id, r);
            break;
        case GIII_USBC_CLOSE: {
            uint32_t v = 0;
            giii_usb_xfer_t *x = req_u32(r, "xfer", &v) ? xfer_find(s, v) : NULL;
            if (x != NULL && !(s->pending.active && s->pending.xfer == x->id)) {
                xfer_free(s, x, true);
            }
            respond_ok(s, id, f->cmd);
            break;
        }
        case GIII_USBC_READ:
            cmd_read(s, id, r);
            break;
        case GIII_USBC_OS_UPDATE: /* the OS slot, not the package volume */
            cmd_os_update(s, id, r);
            break;
        case GIII_USBC_OS_KEY:
            cmd_os_key(s, id, r);
            break;
        case GIII_USBC_SETTINGS_EXPORT:
            cmd_settings_export(s, id);
            break;
        case GIII_USBC_LOGS:
            if (need(s, id, f->cmd, GIII_USB_LINK_DEV)) {
                s->logs_on = req_bool(r, "on", true);
                respond_ok(s, id, f->cmd);
            }
            break;
        default:
            /* everything below touches the package volume */
            if (f->cmd != GIII_USBC_UPLOAD && f->cmd != GIII_USBC_INSTALL &&
                f->cmd != GIII_USBC_UNINSTALL && f->cmd != GIII_USBC_RUN &&
                f->cmd != GIII_USBC_BACKUP && f->cmd != GIII_USBC_RESTORE) {
                respond_err(s, id, f->cmd, GIII_ERR_UNSUPPORTED, "unknown command 0x%02x", f->cmd);
                break;
            }
            if (!volume_free(s, id, f->cmd)) {
                break;
            }
            switch (f->cmd) {
            case GIII_USBC_UPLOAD:
                cmd_upload(s, id, r);
                break;
            case GIII_USBC_INSTALL:
                cmd_install(s, id, r);
                break;
            case GIII_USBC_UNINSTALL:
                cmd_uninstall(s, id, r);
                break;
            case GIII_USBC_RUN:
                cmd_run(s, id, r);
                break;
            case GIII_USBC_BACKUP:
                cmd_backup(s, id, r);
                break;
            default:
                cmd_restore(s, id, r);
                break;
            }
            break;
        }
        break;
    }
    free(r);
}

static void on_frame(void *ctx, const giii_usbp_frame_t *f)
{
    giii_usb_server_t *s = ctx;
    if (f->kind == GIII_USBP_REQ) {
        on_request(s, f);
    } else if (f->kind == GIII_USBP_DATA) {
        on_data(s, f);
    }
    /* RESP / EVT from the PC are not part of the protocol: ignored */
}

/* --- lifecycle ------------------------------------------------------------------------------- */

giii_err_t giii_usb_server_init(giii_usb_server_t *s, const giii_usb_server_config_t *cfg)
{
    if (s == NULL || cfg == NULL || cfg->pm == NULL || cfg->pm->fs == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(s, 0, sizeof(*s));
    s->cfg = *cfg;
    if (s->cfg.max_payload == 0 || s->cfg.max_payload > GIII_USBP_MAX_PAYLOAD) {
        s->cfg.max_payload = GIII_USBP_MAX_PAYLOAD;
    }
    if (s->cfg.max_payload < GIII_USBP_MIN_PAYLOAD) {
        s->cfg.max_payload = GIII_USBP_MIN_PAYLOAD;
    }
    if (s->cfg.max_upload == 0) {
        s->cfg.max_upload = 32u << 20;
    }
    if (s->cfg.staging == NULL) {
        s->cfg.staging = "/staging";
    }
    if (s->cfg.log_ring_size == 0) {
        s->cfg.log_ring_size = 2048;
    }
    s->max_payload = s->cfg.max_payload;
    for (int i = 0; i < GIII_USB_MAX_XFERS; i++) {
        s->xfers[i].fd = -1;
    }
    s->dec = malloc(sizeof(*s->dec));
    s->out = malloc(GIII_USBP_FRAME_MAX);
    s->log_ring = malloc(s->cfg.log_ring_size);
    if (s->dec == NULL || s->out == NULL || s->log_ring == NULL) {
        giii_usb_server_deinit(s);
        return GIII_ERR_NO_MEM;
    }
    giii_usbp_dec_init(s->dec, s->cfg.max_payload, on_frame, NULL, s);
    return GIII_OK;
}

void giii_usb_server_deinit(giii_usb_server_t *s)
{
    if (s->dec != NULL) {
        giii_usb_server_disconnect(s);
    }
    free(s->dec);
    free(s->out);
    free(s->log_ring);
    s->dec = NULL;
    s->out = NULL;
    s->log_ring = NULL;
}

void giii_usb_server_feed(giii_usb_server_t *s, const uint8_t *data, size_t len, int64_t now_us)
{
    s->now_us = now_us;
    giii_usbp_dec_feed(s->dec, data, len);
}

/* Session state only; the decoder is left alone (this may run inside its callback). */
static void reset_session(giii_usb_server_t *s)
{
    withdraw(s);
    for (int i = 0; i < GIII_USB_MAX_XFERS; i++) {
        xfer_free(s, &s->xfers[i], true);
    }
    memset(s->dedup, 0, sizeof(s->dedup));
    bool changed = s->link != GIII_USB_LINK_CHARGE;
    s->link = GIII_USB_LINK_CHARGE;
    s->logs_on = false;
    s->dev_native = false;
    s->max_payload = s->cfg.max_payload;
    if (changed) {
        notify(s, "disconnected");
    }
}

void giii_usb_server_disconnect(giii_usb_server_t *s)
{
    reset_session(s);
    giii_usbp_dec_reset(s->dec);
}

uint8_t giii_usb_server_link(const giii_usb_server_t *s)
{
    return s->link;
}

/* Log ring: records are [u16 len][json payload]. */
static uint32_t ring_used(const giii_usb_server_t *s)
{
    return s->log_head - s->log_tail;
}

static void ring_put(giii_usb_server_t *s, const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        s->log_ring[(s->log_head + i) % s->cfg.log_ring_size] = p[i];
    }
    s->log_head += n;
}

static void ring_get(giii_usb_server_t *s, uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        p[i] = s->log_ring[(s->log_tail + i) % s->cfg.log_ring_size];
    }
    s->log_tail += n;
}

void giii_usb_server_log(giii_usb_server_t *s, char level, const char *tag, const char *msg,
                         int64_t t_us)
{
    if (!s->logs_on || s->log_ring == NULL) {
        return;
    }
    char buf[256];
    jw_t w;
    jw_open(&w, buf, sizeof(buf) - 2);
    jw_i64(&w, "t", t_us);
    char lv[2] = {level, '\0'};
    jw_str(&w, "lvl", lv);
    jw_str(&w, "tag", tag != NULL ? tag : "");
    jw_key(&w, "msg");
    char m[160];
    (void)snprintf(m, sizeof(m), "%s", msg != NULL ? msg : "");
    jw_strval(&w, m);
    jw_close(&w);
    if (w.overflow) {
        return;
    }
    uint8_t hdr[2];
    giii_usbp_put16(hdr, (uint16_t)w.len);
    if (s->cfg.lock != NULL) {
        s->cfg.lock(s->cfg.ctx);
    }
    if (ring_used(s) + 2 + w.len > s->cfg.log_ring_size) {
        s->log_lost++;
    } else {
        ring_put(s, hdr, 2);
        ring_put(s, (const uint8_t *)buf, (uint32_t)w.len);
    }
    if (s->cfg.unlock != NULL) {
        s->cfg.unlock(s->cfg.ctx);
    }
}

static void drain_logs(giii_usb_server_t *s)
{
    for (int k = 0; k < LOG_FRAMES_PER_TICK; k++) {
        uint8_t buf[256];
        uint32_t n = 0;
        uint32_t lost = 0;
        if (s->cfg.lock != NULL) {
            s->cfg.lock(s->cfg.ctx);
        }
        if (ring_used(s) >= 2) {
            uint8_t hdr[2];
            ring_get(s, hdr, 2);
            n = giii_usbp_get16(hdr);
            ring_get(s, buf, n);
        }
        lost = s->log_lost;
        s->log_lost = 0;
        if (s->cfg.unlock != NULL) {
            s->cfg.unlock(s->cfg.ctx);
        }
        if (lost > 0 && s->logs_on) {
            char l[48];
            (void)snprintf(l, sizeof(l), "{\"lost\":%u}", (unsigned)lost);
            send(s, GIII_USBP_EVT, 0, GIII_USBE_LOG_LOST, l, strlen(l));
        }
        if (n == 0) {
            return;
        }
        if (s->logs_on) {
            send(s, GIII_USBP_EVT, 0, GIII_USBE_LOG, buf, n);
        }
    }
}

void giii_usb_server_tick(giii_usb_server_t *s, int64_t now_us)
{
    s->now_us = now_us;
    if (s->pending.active && now_us >= s->pending.deadline_us) {
        giii_usb_pending_t p = s->pending;
        withdraw(s);
        s->timeouts++;
        respond_err(s, p.req, p.cmd, GIII_ERR_TIMEOUT, "no answer on the device");
        notify(s, "prompt timed out");
    }
    for (int i = 0; i < GIII_USB_MAX_XFERS; i++) {
        giii_usb_xfer_t *x = &s->xfers[i];
        if (x->used && now_us - x->last_us > XFER_IDLE_US &&
            !(s->pending.active && s->pending.xfer == x->id)) {
            s->timeouts++;
            xfer_free(s, x, true);
        }
    }
    if (s->link == GIII_USB_LINK_DEV && now_us >= s->dev_until_us) {
        s->link = GIII_USB_LINK_PAIRED;
        s->logs_on = false;
        s->dev_native = false;
        notify(s, "developer session ended");
    }
    drain_logs(s);
}
