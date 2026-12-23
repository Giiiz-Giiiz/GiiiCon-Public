/*
 * Wi-Fi manager (#17): saved networks, connect / reconnect, airplane mode,
 * power save and failures explained in words. The radio is reached through a
 * small backend (ESP-IDF on the device, a fake in tests).
 *
 * Passwords live only here and in the OS settings save; apps and the UI get
 * giii_wifi_network_info_t, which says whether a password exists, never what
 * it is. Being offline is a normal state, not an error: nothing at boot waits
 * for the network.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_WIFI_OFF = 0,  /* airplane mode or disabled */
    GIII_WIFI_IDLE = 1, /* on, nothing to connect to */
    GIII_WIFI_SCANNING = 2,
    GIII_WIFI_CONNECTING = 3, /* associating / waiting for DHCP */
    GIII_WIFI_ONLINE = 4,     /* IP address and internet reachable */
    GIII_WIFI_LIMITED = 5,    /* IP address, but captive portal / no DNS */
    GIII_WIFI_WAITING = 6,    /* failed; retry scheduled */
} giii_wifi_state_t;

typedef enum {
    GIII_WIFI_OK = 0,
    GIII_WIFI_NO_NETWORKS = 1, /* nothing saved */
    GIII_WIFI_NOT_FOUND = 2,   /* no saved network in range */
    GIII_WIFI_AUTH_FAILED = 3, /* wrong password / rejected */
    GIII_WIFI_ASSOC_TIMEOUT = 4,
    GIII_WIFI_DHCP_TIMEOUT = 5,
    GIII_WIFI_LOST = 6, /* connection dropped */
    GIII_WIFI_DNS_FAILED = 7,
    GIII_WIFI_CAPTIVE = 8, /* sign-in page in the way */
    GIII_WIFI_AIRPLANE = 9,
    GIII_WIFI_REASON_COUNT
} giii_wifi_reason_t;

typedef enum {
    GIII_WIFI_PS_NONE = 0, /* lowest latency */
    GIII_WIFI_PS_MIN = 1,  /* default: modem sleep at DTIM */
    GIII_WIFI_PS_MAX = 2,
} giii_wifi_ps_t;

#define GIII_WIFI_MAX_NETWORKS 8
#define GIII_WIFI_MAX_SCAN 16

typedef struct {
    bool used;
    char ssid[33];
    char pass[65]; /* never leaves this module except into the settings save */
    int8_t priority;
    bool hidden;
    uint8_t failures; /* consecutive authentication failures */
} giii_wifi_network_t;

typedef struct {
    char ssid[33];
    bool has_password;
    int8_t priority;
    bool hidden;
    bool auth_failed; /* last attempt was rejected: the owner should re-enter it */
} giii_wifi_network_info_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool open;
} giii_wifi_ap_t;

typedef struct {
    giii_err_t (*radio)(void *ctx, bool on);
    giii_err_t (*scan)(void *ctx);
    giii_err_t (*connect)(void *ctx, const char *ssid, const char *pass);
    giii_err_t (*disconnect)(void *ctx);
    giii_err_t (*power_save)(void *ctx, uint8_t mode);
    void *ctx;
} giii_wifi_backend_t;

typedef struct {
    giii_wifi_backend_t be;
    uint8_t state;
    uint8_t reason;
    bool airplane;
    uint8_t ps;
    giii_wifi_network_t nets[GIII_WIFI_MAX_NETWORKS];
    giii_wifi_ap_t seen[GIII_WIFI_MAX_SCAN];
    uint8_t nseen;
    bool manual_scan;
    giii_err_t scan_error;
    int64_t scan_deadline_us;
    int current;   /* index into nets, -1 none */
    int preferred; /* explicit owner-selected saved network, -1 automatic */
    uint8_t tried; /* bit per net tried in this round */
    int64_t deadline_us;
    int64_t retry_at_us;
    uint32_t backoff_s;
    uint32_t ip;
    uint32_t connects, drops;
    void (*on_state)(void *ctx, uint8_t state, uint8_t reason);
    void *state_ctx;
} giii_wifi_t;

void giii_wifi_init(giii_wifi_t *w, const giii_wifi_backend_t *be);
/* Settings UI only (never exposed to apps). */
giii_err_t giii_wifi_add(giii_wifi_t *w, const char *ssid, const char *pass, int8_t priority,
                         bool hidden);
giii_err_t giii_wifi_forget(giii_wifi_t *w, const char *ssid);
size_t giii_wifi_list(const giii_wifi_t *w, giii_wifi_network_info_t *out, size_t max);
/* Owner Settings scan: also works with no saved networks, preserves an existing
 * connection, and never chooses/connects a saved network when results arrive. */
giii_err_t giii_wifi_scan(giii_wifi_t *w, int64_t now_us);
/* AGAIN while scanning, NOT_FOUND at end; copies only SSID/RSSI/security. */
giii_err_t giii_wifi_scan_item(const giii_wifi_t *w, size_t index, giii_wifi_ap_t *out);
void giii_wifi_scan_failed(giii_wifi_t *w, giii_err_t error, int64_t now_us);
giii_err_t giii_wifi_connect_saved(giii_wifi_t *w, const char *ssid, int64_t now_us);

giii_err_t giii_wifi_enable(giii_wifi_t *w, bool on, int64_t now_us);
void giii_wifi_airplane(giii_wifi_t *w, bool on, int64_t now_us);
giii_err_t giii_wifi_power_save(giii_wifi_t *w, uint8_t mode);

/* Backend events. */
void giii_wifi_scan_done(giii_wifi_t *w, const giii_wifi_ap_t *aps, size_t n, int64_t now_us);
void giii_wifi_associated(giii_wifi_t *w, int64_t now_us);
void giii_wifi_got_ip(giii_wifi_t *w, uint32_t ip, int64_t now_us);
void giii_wifi_disconnected(giii_wifi_t *w, uint8_t reason, int64_t now_us);
/* Result of the reachability probe after DHCP: OK, GIII_WIFI_CAPTIVE or GIII_WIFI_DNS_FAILED. */
void giii_wifi_probe(giii_wifi_t *w, uint8_t result, int64_t now_us);
/* Timeouts and retries. */
void giii_wifi_tick(giii_wifi_t *w, int64_t now_us);

bool giii_wifi_online(const giii_wifi_t *w);
const char *giii_wifi_state_name(uint8_t state);
/* What happened and what the owner can do about it (English; the shell translates). */
const char *giii_wifi_explain(uint8_t reason);

/* Settings persistence (contains passwords: the OS settings save only). */
size_t giii_wifi_save(const giii_wifi_t *w, uint8_t *buf, size_t cap);
giii_err_t giii_wifi_load(giii_wifi_t *w, const uint8_t *buf, size_t len);

#ifdef __cplusplus
}
#endif
