/*
 * Network connections for apps (#17): TCP / UDP (TLS through a provider) as
 * asynchronous, owned handles. Any host may be used by an app the owner gave
 * GIII_PERM_NETWORK; an endpoint allow-list is an extra policy the owner can
 * choose per app, never a precondition for building apps. Connection counts,
 * buffers and deadlines are bounded; everything is reclaimed when the app
 * exits or loses the permission.
 *
 * There is no package-install path here: installs stay with the package
 * manager (USB / signed catalogue, #8 / #19 / #20).
 */
#pragma once

#include "giii/core/supervisor.h"
#include "giii/net/wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_SOCK_TCP = 1,
    GIII_SOCK_UDP = 2, /* "connected" UDP: one peer */
    GIII_SOCK_TLS = 3, /* TCP + TLS with the certificate bundle; needs a TLS-capable backend */
} giii_sock_kind_t;

typedef enum {
    GIII_SOCK_EV_CONNECTED = 1,
    GIII_SOCK_EV_READABLE = 2,
    GIII_SOCK_EV_WRITABLE = 3, /* space again after backpressure */
    GIII_SOCK_EV_CLOSED = 4,   /* peer closed (orderly) */
    GIII_SOCK_EV_ERROR = 5,    /* err tells why; the handle is closed */
} giii_sock_event_t;

#define GIII_SOCK_ST_CONNECTED 0x01
#define GIII_SOCK_ST_CLOSED 0x02
#define GIII_SOCK_ST_ERROR 0x04

typedef struct {
    /* Starts connecting; returns a backend id >= 0, or a giii_err_t < 0. Never blocks. */
    int (*open)(void *ctx, uint8_t kind, const char *host, uint16_t port);
    uint8_t (*poll)(void *ctx, int id, uint32_t *readable, uint32_t *writable, giii_err_t *err);
    int32_t (*send)(void *ctx, int id, const void *data, size_t len);
    int32_t (*recv)(void *ctx, int id, void *buf, size_t cap);
    void (*close)(void *ctx, int id);
    uint8_t max_sockets; /* what the IP stack can actually hold */
    bool tls;
    void *ctx;
} giii_sock_backend_t;

#define GIII_NET_MAX_SOCKETS 16
#define GIII_NET_ALLOW_APPS 4
#define GIII_NET_ALLOW_HOSTS 8

typedef struct {
    bool used;
    uint8_t gen;
    uint8_t kind;
    bool connected;
    bool notified_readable;
    bool want_writable;
    giii_owner_t owner;
    int be_id;
    int64_t deadline_us; /* connect deadline */
    uint64_t sent, received;
} giii_sock_t;

typedef struct {
    char app[48];
    char hosts[GIII_NET_ALLOW_HOSTS][64]; /* "example.com" or "*.example.com" */
    uint8_t n;
} giii_net_allow_t;

typedef struct {
    giii_sock_backend_t be;
    giii_supervisor_t *sup; /* permissions and app ids; NULL = deny everything */
    giii_wifi_t *wifi;      /* NULL = assume a link (tests, Ethernet-less dev setups) */
    void (*deliver)(void *ctx, giii_owner_t owner, uint16_t sock, uint8_t event, giii_err_t err);
    void *ctx;
    uint8_t max_per_app;
    giii_sock_t s[GIII_NET_MAX_SOCKETS];
    giii_net_allow_t allow[GIII_NET_ALLOW_APPS];
    uint32_t refused_offline, refused_policy, timeouts;
} giii_net_t;

typedef struct {
    giii_sock_backend_t backend;
    giii_supervisor_t *sup;
    giii_wifi_t *wifi;
    void (*deliver)(void *ctx, giii_owner_t owner, uint16_t sock, uint8_t event, giii_err_t err);
    void *ctx;
    uint8_t max_per_app; /* default 4 */
} giii_net_config_t;

giii_err_t giii_net_init(giii_net_t *n, const giii_net_config_t *cfg);
/* Registers "giii.net" so app exit / permission revoke close the app's sockets. */
giii_err_t giii_net_attach(giii_net_t *n);

/* Owner policy: restrict an app to these hosts (empty list = remove the restriction). */
giii_err_t giii_net_allowlist(giii_net_t *n, const char *app, const char *const *hosts,
                              uint8_t count);
bool giii_net_host_allowed(const giii_net_t *n, const char *app, const char *host);

giii_err_t giii_net_open(giii_net_t *n, giii_owner_t owner, uint8_t kind, const char *host,
                         uint16_t port, uint32_t timeout_ms, uint16_t *out, char *why,
                         size_t why_len);
/* Bytes accepted; 0 = backpressure (a WRITABLE event follows). */
int32_t giii_net_send(giii_net_t *n, giii_owner_t owner, uint16_t sock, const void *data,
                      size_t len);
int32_t giii_net_recv(giii_net_t *n, giii_owner_t owner, uint16_t sock, void *buf, size_t cap);
giii_err_t giii_net_close(giii_net_t *n, giii_owner_t owner, uint16_t sock);
/* How many more sockets this app could open right now. */
uint8_t giii_net_capacity(const giii_net_t *n, giii_owner_t owner);
const giii_sock_t *giii_net_sock(const giii_net_t *n, uint16_t sock);

/* Polls sockets, enforces deadlines, delivers events. */
void giii_net_tick(giii_net_t *n, int64_t now_us);
/* The link went away: every socket fails with GIII_ERR_UNAVAILABLE. */
void giii_net_link_down(giii_net_t *n);
void giii_net_owner_exit(giii_net_t *n, giii_owner_t owner);

#ifdef __cplusplus
}
#endif
