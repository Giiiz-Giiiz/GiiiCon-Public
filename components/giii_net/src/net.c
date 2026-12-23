#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/net/net.h"

static giii_err_t say(char *why, size_t len, giii_err_t err, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return err;
}

static void on_exit_hook(void *ctx, giii_owner_t owner)
{
    giii_net_owner_exit(ctx, owner);
}

static void fail(giii_net_t *n, giii_sock_t *s, giii_err_t err);

/* The app keeps running without the permission: its sockets fail with DENIED. */
static void on_revoke_hook(void *ctx, giii_owner_t owner, uint32_t perms)
{
    giii_net_t *n = ctx;
    if (perms & GIII_PERM_NETWORK) {
        for (int i = 0; i < GIII_NET_MAX_SOCKETS; i++) {
            if (n->s[i].used && n->s[i].owner == owner) {
                fail(n, &n->s[i], GIII_ERR_DENIED);
            }
        }
    }
}

static const giii_service_header_t k_ops = {.struct_size = sizeof(giii_service_header_t),
                                            .major = 1,
                                            .minor = 0,
                                            .maturity = GIII_MATURITY_EXPERIMENTAL};

giii_err_t giii_net_init(giii_net_t *n, const giii_net_config_t *cfg)
{
    if (n == NULL || cfg == NULL || cfg->backend.open == NULL || cfg->backend.poll == NULL ||
        cfg->backend.close == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(n, 0, sizeof(*n));
    n->be = cfg->backend;
    if (n->be.max_sockets == 0 || n->be.max_sockets > GIII_NET_MAX_SOCKETS) {
        n->be.max_sockets = GIII_NET_MAX_SOCKETS;
    }
    n->sup = cfg->sup;
    n->wifi = cfg->wifi;
    n->deliver = cfg->deliver;
    n->ctx = cfg->ctx;
    n->max_per_app = cfg->max_per_app != 0 ? cfg->max_per_app : 4;
    return GIII_OK;
}

giii_err_t giii_net_attach(giii_net_t *n)
{
    if (n->sup == NULL) {
        return GIII_ERR_STATE;
    }
    giii_service_desc_t d = {.name = "giii.net",
                             .ops = &k_ops,
                             .on_owner_exit = on_exit_hook,
                             .on_permission_revoked = on_revoke_hook,
                             .ctx = n};
    return giii_registry_add(&n->sup->services, &d);
}

static const char *app_of(const giii_net_t *n, giii_owner_t owner)
{
    giii_app_instance_t *a = n->sup != NULL ? giii_sup_app(n->sup, owner) : NULL;
    return a != NULL && a->desc != NULL && a->desc->id != NULL ? a->desc->id : "";
}

giii_err_t giii_net_allowlist(giii_net_t *n, const char *app, const char *const *hosts,
                              uint8_t count)
{
    if (app == NULL || app[0] == '\0' || strlen(app) >= 48 || count > GIII_NET_ALLOW_HOSTS) {
        return GIII_ERR_INVALID_ARG;
    }
    for (uint8_t i = 0; i < count; i++) {
        if (hosts[i] == NULL || hosts[i][0] == '\0' || strlen(hosts[i]) >= 64) {
            return GIII_ERR_INVALID_ARG;
        }
    }
    giii_net_allow_t *slot = NULL;
    for (int i = 0; i < GIII_NET_ALLOW_APPS; i++) {
        if (strcmp(n->allow[i].app, app) == 0) {
            slot = &n->allow[i];
            break;
        }
    }
    if (count == 0) {
        if (slot != NULL) {
            memset(slot, 0, sizeof(*slot));
        }
        return GIII_OK;
    }
    for (int i = 0; slot == NULL && i < GIII_NET_ALLOW_APPS; i++) {
        if (n->allow[i].app[0] == '\0') {
            slot = &n->allow[i];
        }
    }
    if (slot == NULL) {
        return GIII_ERR_NO_SPACE;
    }
    memset(slot, 0, sizeof(*slot));
    (void)snprintf(slot->app, sizeof(slot->app), "%s", app);
    for (uint8_t i = 0; i < count; i++) {
        (void)snprintf(slot->hosts[i], sizeof(slot->hosts[i]), "%s", hosts[i]);
    }
    slot->n = count;
    return GIII_OK;
}

static bool host_match(const char *pattern, const char *host)
{
    if (strncmp(pattern, "*.", 2) == 0) {
        size_t pl = strlen(pattern + 1); /* ".example.com" */
        size_t hl = strlen(host);
        return hl > pl && strcmp(host + hl - pl, pattern + 1) == 0;
    }
    return strcmp(pattern, host) == 0;
}

bool giii_net_host_allowed(const giii_net_t *n, const char *app, const char *host)
{
    for (int i = 0; i < GIII_NET_ALLOW_APPS; i++) {
        const giii_net_allow_t *a = &n->allow[i];
        if (a->app[0] != '\0' && strcmp(a->app, app) == 0) {
            for (uint8_t k = 0; k < a->n; k++) {
                if (host_match(a->hosts[k], host)) {
                    return true;
                }
            }
            return false;
        }
    }
    return true; /* no restriction chosen by the owner */
}

static uint8_t count_owner(const giii_net_t *n, giii_owner_t owner, uint8_t *total)
{
    uint8_t c = 0;
    *total = 0;
    for (int i = 0; i < GIII_NET_MAX_SOCKETS; i++) {
        if (n->s[i].used) {
            (*total)++;
            c = (uint8_t)(c + (n->s[i].owner == owner ? 1 : 0));
        }
    }
    return c;
}

uint8_t giii_net_capacity(const giii_net_t *n, giii_owner_t owner)
{
    uint8_t total;
    uint8_t mine = count_owner(n, owner, &total);
    uint8_t by_app = mine >= n->max_per_app ? 0 : (uint8_t)(n->max_per_app - mine);
    uint8_t by_stack = total >= n->be.max_sockets ? 0 : (uint8_t)(n->be.max_sockets - total);
    return by_app < by_stack ? by_app : by_stack;
}

static bool valid_host(const char *h)
{
    size_t len = h != NULL ? strlen(h) : 0;
    if (len == 0 || len > 253) {
        return false;
    }
    for (const char *c = h; *c; c++) {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') ||
              *c == '.' || *c == '-' || *c == ':' || *c == '_')) {
            return false;
        }
    }
    return true;
}

static uint16_t id_of(const giii_net_t *n, const giii_sock_t *s)
{
    return (uint16_t)(((unsigned)s->gen << 8) | (unsigned)(s - n->s + 1));
}

static giii_sock_t *sock_of(giii_net_t *n, uint16_t id, giii_owner_t owner)
{
    unsigned idx = id & 0xFFu;
    if (idx == 0 || idx > GIII_NET_MAX_SOCKETS) {
        return NULL;
    }
    giii_sock_t *s = &n->s[idx - 1];
    if (!s->used || s->gen != (uint8_t)(id >> 8) || s->owner != owner) {
        return NULL;
    }
    return s;
}

const giii_sock_t *giii_net_sock(const giii_net_t *n, uint16_t id)
{
    unsigned idx = id & 0xFFu;
    if (idx == 0 || idx > GIII_NET_MAX_SOCKETS) {
        return NULL;
    }
    const giii_sock_t *s = &n->s[idx - 1];
    return s->used && s->gen == (uint8_t)(id >> 8) ? s : NULL;
}

giii_err_t giii_net_open(giii_net_t *n, giii_owner_t owner, uint8_t kind, const char *host,
                         uint16_t port, uint32_t timeout_ms, uint16_t *out, char *why,
                         size_t why_len)
{
    if (n->sup == NULL || !giii_sup_has_perm(n->sup, owner, GIII_PERM_NETWORK)) {
        return say(why, why_len, GIII_ERR_DENIED, "network permission is not granted");
    }
    if (kind < GIII_SOCK_TCP || kind > GIII_SOCK_TLS || port == 0 || !valid_host(host)) {
        return say(why, why_len, GIII_ERR_INVALID_ARG, "invalid socket kind, host or port");
    }
    if (kind == GIII_SOCK_TLS && !n->be.tls) {
        return say(why, why_len, GIII_ERR_UNSUPPORTED, "TLS is not available on this backend");
    }
    const char *app = app_of(n, owner);
    if (!giii_net_host_allowed(n, app, host)) {
        n->refused_policy++;
        return say(why, why_len, GIII_ERR_DENIED,
                   "the owner limited this app to certain hosts; %s is not one of them", host);
    }
    if (n->wifi != NULL && !giii_wifi_online(n->wifi) && n->wifi->state != GIII_WIFI_LIMITED) {
        n->refused_offline++;
        return say(why, why_len, GIII_ERR_UNAVAILABLE, "offline: %s",
                   giii_wifi_explain(n->wifi->reason != GIII_WIFI_OK ? n->wifi->reason
                                                                     : GIII_WIFI_NOT_FOUND));
    }
    if (giii_net_capacity(n, owner) == 0) {
        return say(why, why_len, GIII_ERR_QUOTA, "too many open connections (app %u, stack %u)",
                   n->max_per_app, n->be.max_sockets);
    }
    giii_sock_t *s = NULL;
    for (int i = 0; i < GIII_NET_MAX_SOCKETS; i++) {
        if (!n->s[i].used) {
            s = &n->s[i];
            break;
        }
    }
    if (s == NULL) {
        return say(why, why_len, GIII_ERR_QUOTA, "no socket slot");
    }
    int id = n->be.open(n->be.ctx, kind, host, port);
    if (id < 0) {
        return say(why, why_len, (giii_err_t)id, "could not start the connection");
    }
    uint8_t gen = (uint8_t)(s->gen == 255 ? 1 : s->gen + 1);
    memset(s, 0, sizeof(*s));
    s->used = true;
    s->gen = gen;
    s->kind = kind;
    s->owner = owner;
    s->be_id = id;
    s->connected = kind == GIII_SOCK_UDP;
    uint32_t t = timeout_ms != 0 ? timeout_ms : 15000;
    s->deadline_us =
        n->sup->cfg.platform->monotonic_us(n->sup->cfg.platform->ctx) + (int64_t)t * 1000;
    *out = id_of(n, s);
    return GIII_OK;
}

static void free_sock(giii_net_t *n, giii_sock_t *s)
{
    n->be.close(n->be.ctx, s->be_id);
    uint8_t gen = s->gen;
    memset(s, 0, sizeof(*s));
    s->gen = gen;
}

static void fail(giii_net_t *n, giii_sock_t *s, giii_err_t err)
{
    giii_owner_t owner = s->owner;
    uint16_t id = id_of(n, s);
    free_sock(n, s);
    if (n->deliver != NULL) {
        n->deliver(n->ctx, owner, id, GIII_SOCK_EV_ERROR, err);
    }
}

int32_t giii_net_send(giii_net_t *n, giii_owner_t owner, uint16_t sock, const void *data,
                      size_t len)
{
    giii_sock_t *s = sock_of(n, sock, owner);
    if (s == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (!s->connected) {
        return GIII_ERR_AGAIN;
    }
    int32_t w = n->be.send != NULL ? n->be.send(n->be.ctx, s->be_id, data, len) : GIII_ERR_IO;
    if (w > 0) {
        s->sent += (uint64_t)w;
    }
    if (w >= 0 && (size_t)w < len) {
        s->want_writable = true; /* backpressure: tell the app when there is room again */
    }
    return w;
}

int32_t giii_net_recv(giii_net_t *n, giii_owner_t owner, uint16_t sock, void *buf, size_t cap)
{
    giii_sock_t *s = sock_of(n, sock, owner);
    if (s == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    int32_t r = n->be.recv != NULL ? n->be.recv(n->be.ctx, s->be_id, buf, cap) : GIII_ERR_IO;
    if (r > 0) {
        s->received += (uint64_t)r;
    }
    s->notified_readable = false; /* edge: notify again when more arrives */
    return r;
}

giii_err_t giii_net_close(giii_net_t *n, giii_owner_t owner, uint16_t sock)
{
    giii_sock_t *s = sock_of(n, sock, owner);
    if (s == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    free_sock(n, s);
    return GIII_OK;
}

void giii_net_tick(giii_net_t *n, int64_t now)
{
    for (int i = 0; i < GIII_NET_MAX_SOCKETS; i++) {
        giii_sock_t *s = &n->s[i];
        if (!s->used) {
            continue;
        }
        uint32_t readable = 0;
        uint32_t writable = 0;
        giii_err_t err = GIII_OK;
        uint8_t st = n->be.poll(n->be.ctx, s->be_id, &readable, &writable, &err);
        uint16_t id = id_of(n, s);
        if (st & GIII_SOCK_ST_ERROR) {
            fail(n, s, err != GIII_OK ? err : GIII_ERR_IO);
            continue;
        }
        if (!s->connected) {
            if (st & GIII_SOCK_ST_CONNECTED) {
                s->connected = true;
                if (n->deliver != NULL) {
                    n->deliver(n->ctx, s->owner, id, GIII_SOCK_EV_CONNECTED, GIII_OK);
                }
            } else if (now >= s->deadline_us) {
                n->timeouts++;
                fail(n, s, GIII_ERR_TIMEOUT);
                continue;
            }
        }
        if (readable > 0 && !s->notified_readable) {
            s->notified_readable = true;
            if (n->deliver != NULL) {
                n->deliver(n->ctx, s->owner, id, GIII_SOCK_EV_READABLE, GIII_OK);
            }
        }
        if (s->want_writable && writable > 0) {
            s->want_writable = false;
            if (n->deliver != NULL) {
                n->deliver(n->ctx, s->owner, id, GIII_SOCK_EV_WRITABLE, GIII_OK);
            }
        }
        if ((st & GIII_SOCK_ST_CLOSED) && readable == 0) {
            giii_owner_t owner = s->owner;
            free_sock(n, s);
            if (n->deliver != NULL) {
                n->deliver(n->ctx, owner, id, GIII_SOCK_EV_CLOSED, GIII_OK);
            }
        }
    }
}

void giii_net_link_down(giii_net_t *n)
{
    for (int i = 0; i < GIII_NET_MAX_SOCKETS; i++) {
        if (n->s[i].used) {
            fail(n, &n->s[i], GIII_ERR_UNAVAILABLE);
        }
    }
}

void giii_net_owner_exit(giii_net_t *n, giii_owner_t owner)
{
    for (int i = 0; i < GIII_NET_MAX_SOCKETS; i++) {
        if (n->s[i].used && n->s[i].owner == owner) {
            free_sock(n, &n->s[i]); /* nothing is delivered to an app that is gone */
        }
    }
}
