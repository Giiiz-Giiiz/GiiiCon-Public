#include "giii/net/ble.h"
#include "giii/net/ble_adapters.h"
#include "giii/net/blemidi.h"
#include "giii/net/net.h"
#include "giii/net/wifi.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii_test.h"

/* --- shared supervisor ----------------------------------------------------------- */

static giii_platform_fake_t s_fake;
static giii_platform_t s_plat;
static giii_supervisor_t s_sup;
static giii_app_instance_t s_apps[4];
static giii_owner_t s_a, s_b;

static giii_err_t rt_create(void *ctx, giii_app_instance_t *inst, void **state)
{
    (void)ctx;
    *state = inst;
    return GIII_OK;
}

static giii_err_t rt_deliver(void *ctx, giii_app_instance_t *inst, void *state,
                             const giii_event_t *ev)
{
    (void)ctx;
    (void)inst;
    (void)state;
    (void)ev;
    return GIII_OK;
}

static const giii_runtime_t s_rt = {.name = "t", .create = rt_create, .deliver = rt_deliver};
static const giii_app_desc_t s_app_a = {.id = "dev.t.weather",
                                        .sdk_min = GIII_SDK_VERSION,
                                        .runtime = "t",
                                        .permissions = GIII_PERM_NETWORK | GIII_PERM_BLUETOOTH};
static const giii_app_desc_t s_app_b = {.id = "dev.t.synth",
                                        .sdk_min = GIII_SDK_VERSION,
                                        .runtime = "t",
                                        .permissions = GIII_PERM_NETWORK | GIII_PERM_BLUETOOTH};

static void sup_setup(void)
{
    giii_platform_fake_init(&s_fake, &s_plat);
    s_fake.now_us = 1000000;
    giii_supervisor_config_t cfg = {.platform = &s_plat, .max_apps = 4, .mem_pool_bytes = 1000};
    giii_sup_init(&s_sup, &cfg, s_apps);
    giii_sup_add_runtime(&s_sup, &s_rt);
    char why[64];
    giii_sup_launch(&s_sup, &s_app_a, true, &s_a, why, sizeof(why));
    giii_sup_launch(&s_sup, &s_app_b, false, &s_b, why, sizeof(why));
    giii_sup_grant(&s_sup, s_a, GIII_PERM_NETWORK | GIII_PERM_BLUETOOTH);
    giii_sup_grant(&s_sup, s_b, GIII_PERM_NETWORK | GIII_PERM_BLUETOOTH);
}

/* --- Wi-Fi ------------------------------------------------------------------------- */

static int s_radio_on, s_scans, s_connects, s_disconnects;
static giii_err_t s_scan_error;
static char s_last_ssid[33];
static char s_last_pass[65];

static giii_err_t f_radio(void *c, bool on)
{
    (void)c;
    s_radio_on = on;
    return GIII_OK;
}
static giii_err_t f_scan(void *c)
{
    (void)c;
    s_scans++;
    return s_scan_error;
}
static giii_err_t f_connect(void *c, const char *ssid, const char *pass)
{
    (void)c;
    s_connects++;
    (void)snprintf(s_last_ssid, sizeof(s_last_ssid), "%s", ssid);
    (void)snprintf(s_last_pass, sizeof(s_last_pass), "%s", pass);
    return GIII_OK;
}
static giii_err_t f_disconnect(void *c)
{
    (void)c;
    s_disconnects++;
    return GIII_OK;
}

static giii_wifi_t s_w;

static void wifi_setup(void)
{
    s_radio_on = s_scans = s_connects = s_disconnects = 0;
    s_scan_error = GIII_OK;
    giii_wifi_backend_t be = {
        .radio = f_radio, .scan = f_scan, .connect = f_connect, .disconnect = f_disconnect};
    giii_wifi_init(&s_w, &be);
}

static const giii_wifi_ap_t k_aps[] = {{"cafe", -40, true}, {"home", -70, false}, {"x", -30, true}};

static void test_wifi_owner_scan(void)
{
    wifi_setup();
    giii_wifi_ap_t ap;
    CHECK(giii_wifi_scan(&s_w, 0) == GIII_OK);
    CHECK(s_radio_on && s_scans == 1 && s_connects == 0);
    CHECK(giii_wifi_scan_item(&s_w, 0, &ap) == GIII_ERR_AGAIN);
    CHECK(giii_wifi_scan(&s_w, 1) == GIII_ERR_BUSY);
    giii_wifi_scan_done(&s_w, k_aps, 3, 100);
    CHECK(s_w.state == GIII_WIFI_IDLE && s_connects == 0);
    CHECK(giii_wifi_scan_item(&s_w, 0, &ap) == GIII_OK);
    CHECK(strcmp(ap.ssid, "cafe") == 0 && ap.rssi == -40 && ap.open);
    CHECK(giii_wifi_scan_item(&s_w, 1, &ap) == GIII_OK && !ap.open);
    CHECK(giii_wifi_scan_item(&s_w, 3, &ap) == GIII_ERR_NOT_FOUND && ap.ssid[0] == '\0');
    CHECK(giii_wifi_scan_item(&s_w, 0, NULL) == GIII_ERR_INVALID_ARG);

    CHECK(giii_wifi_add(&s_w, "home", "correct horse", 0, false) == GIII_OK);
    CHECK(giii_wifi_enable(&s_w, true, 1000) == GIII_OK);
    giii_wifi_scan_done(&s_w, k_aps, 3, 2000);
    giii_wifi_got_ip(&s_w, 123, 3000);
    CHECK(giii_wifi_online(&s_w));
    int connects = s_connects;
    CHECK(giii_wifi_scan(&s_w, 4000) == GIII_OK);
    giii_wifi_scan_done(&s_w, k_aps, 3, 5000);
    CHECK(giii_wifi_online(&s_w) && s_w.ip == 123 && s_connects == connects);
    CHECK(giii_wifi_scan(&s_w, 6000) == GIII_OK);
    giii_wifi_tick(&s_w, 10006000);
    CHECK(giii_wifi_online(&s_w) && giii_wifi_scan_item(&s_w, 0, &ap) == GIII_ERR_TIMEOUT);
    giii_wifi_scan_done(&s_w, k_aps, 3, 10007000); /* late completion is ignored */
    CHECK(giii_wifi_scan_item(&s_w, 0, &ap) == GIII_ERR_TIMEOUT && s_connects == connects);

    CHECK(giii_wifi_scan(&s_w, 10008000) == GIII_OK);
    giii_wifi_scan_failed(&s_w, GIII_ERR_IO, 10009000);
    CHECK(giii_wifi_scan_item(&s_w, 0, &ap) == GIII_ERR_IO);
    s_scan_error = GIII_ERR_BUSY;
    CHECK(giii_wifi_scan(&s_w, 10010000) == GIII_ERR_BUSY);
    CHECK(!s_w.manual_scan && giii_wifi_online(&s_w));
    s_scan_error = GIII_OK;
    CHECK(giii_wifi_scan(&s_w, 10011000) == GIII_OK);
    giii_wifi_airplane(&s_w, true, 10012000);
    CHECK(giii_wifi_scan(&s_w, 10013000) == GIII_ERR_DENIED);
    CHECK(giii_wifi_scan_item(&s_w, 0, &ap) == GIII_ERR_CANCELLED);
    giii_wifi_scan_done(&s_w, k_aps, 3, 10014000);
    CHECK(s_w.nseen == 0 && !s_radio_on);
    CHECK(giii_wifi_add(&s_w, "cafe", NULL, 100, false) == GIII_OK);
    CHECK(giii_wifi_connect_saved(&s_w, "home", 10015000) == GIII_OK);
    giii_wifi_scan_done(&s_w, k_aps, 3, 10016000);
    CHECK(strcmp(s_last_ssid, "home") == 0); /* explicit owner choice beats priority/RSSI */
    giii_wifi_got_ip(&s_w, 123, 10017000);
    CHECK(giii_wifi_add(&s_w, "hidden", "secret pass", 0, true) == GIII_OK);
    CHECK(giii_wifi_connect_saved(&s_w, "hidden", 10018000) == GIII_OK);
    giii_wifi_scan_done(&s_w, NULL, 0, 10019000);
    CHECK(strcmp(s_last_ssid, "hidden") == 0);
}

static void test_wifi_connect_priority_and_secrets(void)
{
    wifi_setup();
    CHECK(giii_wifi_enable(&s_w, true, 0) == GIII_OK);
    CHECK(s_w.state == GIII_WIFI_IDLE && s_w.reason == GIII_WIFI_NO_NETWORKS);
    CHECK_CONTAINS(giii_wifi_explain(s_w.reason), "Settings");
    CHECK(giii_wifi_add(&s_w, "home", "short", 0, false) == GIII_ERR_INVALID_ARG);
    CHECK(giii_wifi_add(&s_w, "home", "correct horse", 5, false) == GIII_OK);
    CHECK(giii_wifi_add(&s_w, "cafe", NULL, 0, false) == GIII_OK);
    CHECK(giii_wifi_add(&s_w, "", "xxxxxxxx", 0, false) == GIII_ERR_INVALID_ARG);
    giii_wifi_network_info_t info[8];
    CHECK(giii_wifi_list(&s_w, info, 8) == 2);
    CHECK(info[0].has_password && !info[1].has_password);
    CHECK(sizeof(info[0]) < sizeof(s_w.nets[0])); /* no field to carry a password */
    CHECK(giii_wifi_enable(&s_w, true, 0) == GIII_OK);
    CHECK(s_w.state == GIII_WIFI_SCANNING && s_scans == 1 && s_radio_on);
    giii_wifi_scan_done(&s_w, k_aps, 3, 1000);
    /* priority beats the stronger signal */
    CHECK(s_w.state == GIII_WIFI_CONNECTING && strcmp(s_last_ssid, "home") == 0);
    CHECK(strcmp(s_last_pass, "correct horse") == 0);
    giii_wifi_associated(&s_w, 2000);
    giii_wifi_got_ip(&s_w, 0x0A00000A, 3000);
    CHECK(giii_wifi_online(&s_w) && s_w.connects == 1);
    giii_wifi_probe(&s_w, GIII_WIFI_CAPTIVE, 4000);
    CHECK(s_w.state == GIII_WIFI_LIMITED && s_w.reason == GIII_WIFI_CAPTIVE);
    CHECK_CONTAINS(giii_wifi_explain(s_w.reason), "sign-in");
    giii_wifi_probe(&s_w, GIII_WIFI_OK, 5000);
    CHECK(giii_wifi_online(&s_w));
    CHECK(giii_wifi_forget(&s_w, "home") == GIII_OK);
    CHECK(s_disconnects == 1 && s_w.state == GIII_WIFI_IDLE);
    CHECK(strcmp(s_w.nets[0].pass, "") == 0); /* wiped */
}

static void test_wifi_failures_and_retry(void)
{
    wifi_setup();
    giii_wifi_add(&s_w, "home", "correct horse", 5, false);
    giii_wifi_add(&s_w, "cafe", NULL, 0, false);
    giii_wifi_enable(&s_w, true, 0);
    giii_wifi_scan_done(&s_w, k_aps, 3, 0);
    giii_wifi_disconnected(&s_w, GIII_WIFI_AUTH_FAILED, 100);
    CHECK(strcmp(s_last_ssid, "cafe") == 0 && s_w.state == GIII_WIFI_CONNECTING); /* next one */
    int64_t t = 100;
    giii_wifi_tick(&s_w, t += 16000000); /* association timeout */
    CHECK(s_w.state == GIII_WIFI_WAITING && s_w.reason == GIII_WIFI_ASSOC_TIMEOUT);
    int64_t first = s_w.retry_at_us - t;
    giii_wifi_tick(&s_w, s_w.retry_at_us);
    CHECK(s_w.state == GIII_WIFI_SCANNING);
    giii_wifi_scan_done(&s_w, NULL, 0, t);
    CHECK(s_w.state == GIII_WIFI_WAITING && s_w.reason == GIII_WIFI_NOT_FOUND);
    CHECK(s_w.retry_at_us - t > first); /* backoff grows */
    for (int i = 0; i < 12; i++) {
        giii_wifi_tick(&s_w, s_w.retry_at_us);
        giii_wifi_scan_done(&s_w, NULL, 0, s_w.retry_at_us);
    }
    CHECK(s_w.backoff_s == 300); /* capped */
    /* DHCP never answers */
    giii_wifi_tick(&s_w, s_w.retry_at_us);
    t = s_w.retry_at_us;
    giii_wifi_scan_done(&s_w, k_aps, 3, t);
    giii_wifi_associated(&s_w, t);
    giii_wifi_tick(&s_w, t + 11000000);
    CHECK(s_w.reason == GIII_WIFI_DHCP_TIMEOUT || s_w.state == GIII_WIFI_CONNECTING);
    /* home keeps rejecting the password: after 3 failures it is no longer tried */
    wifi_setup();
    giii_wifi_add(&s_w, "home", "wrong password", 5, false);
    giii_wifi_enable(&s_w, true, 0);
    for (int i = 0; i < 3; i++) {
        giii_wifi_tick(&s_w, s_w.retry_at_us); /* next round */
        giii_wifi_scan_done(&s_w, k_aps, 3, 0);
        giii_wifi_disconnected(&s_w, GIII_WIFI_AUTH_FAILED, 0);
    }
    int before = s_connects;
    giii_wifi_tick(&s_w, s_w.retry_at_us);
    giii_wifi_scan_done(&s_w, k_aps, 3, 0);
    CHECK(s_connects == before && s_w.reason == GIII_WIFI_AUTH_FAILED);
    giii_wifi_network_info_t info[2];
    giii_wifi_list(&s_w, info, 2);
    CHECK(info[0].auth_failed);
    /* a drop while online retries quickly */
    wifi_setup();
    giii_wifi_add(&s_w, "cafe", NULL, 0, false);
    giii_wifi_enable(&s_w, true, 0);
    giii_wifi_scan_done(&s_w, k_aps, 3, 0);
    giii_wifi_got_ip(&s_w, 1, 0);
    giii_wifi_disconnected(&s_w, GIII_WIFI_LOST, 50);
    CHECK(s_w.state == GIII_WIFI_WAITING && s_w.retry_at_us == 50 + 2000000 && s_w.drops == 1);
    /* airplane mode */
    giii_wifi_airplane(&s_w, true, 100);
    CHECK(s_w.state == GIII_WIFI_OFF && !s_radio_on && s_w.reason == GIII_WIFI_AIRPLANE);
    CHECK(giii_wifi_enable(&s_w, true, 100) == GIII_ERR_STATE);
    giii_wifi_airplane(&s_w, false, 200);
    CHECK(s_w.state == GIII_WIFI_SCANNING && s_radio_on);
}

static void test_wifi_persistence(void)
{
    wifi_setup();
    giii_wifi_add(&s_w, "home", "correct horse", 5, false);
    giii_wifi_add(&s_w, "hidden-lab", "abcdefgh", -1, true);
    uint8_t buf[512];
    size_t n = giii_wifi_save(&s_w, buf, sizeof(buf));
    CHECK(n > 0 && giii_wifi_save(&s_w, buf, 10) == 0);
    giii_wifi_t w2;
    giii_wifi_init(&w2, NULL);
    CHECK(giii_wifi_load(&w2, buf, n) == GIII_OK);
    CHECK(strcmp(w2.nets[0].pass, "correct horse") == 0 && w2.nets[1].hidden &&
          w2.nets[1].priority == -1);
    for (size_t i = 0; i < n; i += 7) {
        buf[i] ^= 0x10;
        giii_wifi_t w3;
        giii_wifi_init(&w3, NULL);
        CHECK(giii_wifi_load(&w3, buf, n) == GIII_ERR_CORRUPT);
        buf[i] ^= 0x10;
    }
}

/* --- sockets ---------------------------------------------------------------------------- */

typedef struct {
    bool used;
    uint8_t st;
    uint32_t readable, writable;
    giii_err_t err;
    int closes;
    char host[64];
} fsock_t;

static fsock_t s_fs[8];
static int s_closes;

static int fs_open(void *c, uint8_t kind, const char *host, uint16_t port)
{
    (void)c;
    (void)kind;
    (void)port;
    for (int i = 0; i < 8; i++) {
        if (!s_fs[i].used) {
            memset(&s_fs[i], 0, sizeof(s_fs[i]));
            s_fs[i].used = true;
            s_fs[i].writable = 1000;
            (void)snprintf(s_fs[i].host, sizeof(s_fs[i].host), "%s", host);
            return i;
        }
    }
    return GIII_ERR_NO_MEM;
}
static uint8_t fs_poll(void *c, int id, uint32_t *r, uint32_t *w, giii_err_t *err)
{
    (void)c;
    *r = s_fs[id].readable;
    *w = s_fs[id].writable;
    *err = s_fs[id].err;
    return s_fs[id].st;
}
static int32_t fs_send(void *c, int id, const void *d, size_t len)
{
    (void)c;
    (void)d;
    uint32_t n = len < s_fs[id].writable ? (uint32_t)len : s_fs[id].writable;
    s_fs[id].writable -= n;
    return (int32_t)n;
}
static int32_t fs_recv(void *c, int id, void *buf, size_t cap)
{
    (void)c;
    uint32_t n = cap < s_fs[id].readable ? (uint32_t)cap : s_fs[id].readable;
    memset(buf, 'x', n);
    s_fs[id].readable -= n;
    return (int32_t)n;
}
static void fs_close(void *c, int id)
{
    (void)c;
    s_fs[id].used = false;
    s_closes++;
}

typedef struct {
    giii_owner_t owner;
    uint16_t sock;
    uint8_t ev;
    giii_err_t err;
} sev_t;

static sev_t s_sev[64];
static int s_nsev;

static void on_sock(void *ctx, giii_owner_t owner, uint16_t sock, uint8_t ev, giii_err_t err)
{
    (void)ctx;
    if (s_nsev < 64) {
        s_sev[s_nsev++] = (sev_t){owner, sock, ev, err};
    }
}

static giii_net_t s_net;

static void net_setup(giii_wifi_t *wifi)
{
    sup_setup();
    memset(s_fs, 0, sizeof(s_fs));
    s_closes = 0;
    s_nsev = 0;
    giii_net_config_t cfg = {.backend = {.open = fs_open,
                                         .poll = fs_poll,
                                         .send = fs_send,
                                         .recv = fs_recv,
                                         .close = fs_close,
                                         .max_sockets = 6},
                             .sup = &s_sup,
                             .wifi = wifi,
                             .deliver = on_sock,
                             .max_per_app = 3};
    CHECK(giii_net_init(&s_net, &cfg) == GIII_OK);
    CHECK(giii_net_attach(&s_net) == GIII_OK);
}

static void test_sockets_policy_and_limits(void)
{
    net_setup(NULL);
    char why[128];
    uint16_t h;
    giii_sup_revoke(&s_sup, s_a, GIII_PERM_NETWORK);
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TCP, "example.org", 80, 0, &h, why, sizeof(why)) ==
          GIII_ERR_DENIED);
    giii_sup_grant(&s_sup, s_a, GIII_PERM_NETWORK);
    /* any host: no maker allow-list */
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TCP, "my-own-server.example", 9000, 0, &h, why,
                        sizeof(why)) == GIII_OK);
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TLS, "example.org", 443, 0, &h, why, sizeof(why)) ==
          GIII_ERR_UNSUPPORTED);
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TCP, "bad host!", 80, 0, &h, why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG);
    /* the owner may choose to restrict an app */
    const char *hosts[] = {"api.weather.example", "*.cdn.example"};
    CHECK(giii_net_allowlist(&s_net, "dev.t.weather", hosts, 2) == GIII_OK);
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TCP, "tracker.example", 80, 0, &h, why,
                        sizeof(why)) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "owner limited");
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TCP, "img.cdn.example", 80, 0, &h, why,
                        sizeof(why)) == GIII_OK);
    CHECK(!giii_net_host_allowed(&s_net, "dev.t.weather", "cdn.example"));
    CHECK(giii_net_host_allowed(&s_net, "dev.t.synth", "tracker.example")); /* others untouched */
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_UDP, "api.weather.example", 53, 0, &h, why,
                        sizeof(why)) == GIII_OK);
    CHECK(giii_net_capacity(&s_net, s_a) == 0);
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TCP, "api.weather.example", 80, 0, &h, why,
                        sizeof(why)) == GIII_ERR_QUOTA);
    CHECK(giii_net_capacity(&s_net, s_b) == 3);
    CHECK(giii_net_allowlist(&s_net, "dev.t.weather", NULL, 0) == GIII_OK);
    CHECK(giii_net_host_allowed(&s_net, "dev.t.weather", "tracker.example"));

    /* offline is explained, not a hang */
    giii_wifi_t w;
    wifi_setup();
    giii_wifi_init(&w, NULL);
    w.state = GIII_WIFI_WAITING;
    w.reason = GIII_WIFI_AUTH_FAILED;
    s_net.wifi = &w;
    CHECK(giii_net_open(&s_net, s_b, GIII_SOCK_TCP, "example.org", 80, 0, &h, why, sizeof(why)) ==
          GIII_ERR_UNAVAILABLE);
    CHECK_CONTAINS(why, "password");
}

static void test_sockets_events_and_reclaim(void)
{
    net_setup(NULL);
    char why[96];
    uint16_t h, h2;
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TCP, "example.org", 80, 1000, &h, why,
                        sizeof(why)) == GIII_OK);
    CHECK(giii_net_send(&s_net, s_a, h, "x", 1) == GIII_ERR_AGAIN);        /* not connected yet */
    CHECK(giii_net_send(&s_net, s_b, h, "x", 1) == GIII_ERR_STALE_HANDLE); /* not b's */
    int be = 0;
    s_fs[be].st = GIII_SOCK_ST_CONNECTED;
    giii_net_tick(&s_net, s_fake.now_us);
    CHECK(s_nsev == 1 && s_sev[0].ev == GIII_SOCK_EV_CONNECTED && s_sev[0].owner == s_a);
    /* backpressure */
    s_fs[be].writable = 10;
    char big[100] = {0};
    CHECK(giii_net_send(&s_net, s_a, h, big, sizeof(big)) == 10);
    giii_net_tick(&s_net, s_fake.now_us);
    CHECK(s_nsev == 1); /* no room yet */
    s_fs[be].writable = 500;
    giii_net_tick(&s_net, s_fake.now_us);
    CHECK(s_sev[s_nsev - 1].ev == GIII_SOCK_EV_WRITABLE);
    /* readable is edge-triggered until the app reads */
    s_fs[be].readable = 40;
    giii_net_tick(&s_net, s_fake.now_us);
    giii_net_tick(&s_net, s_fake.now_us);
    int readable = 0;
    for (int i = 0; i < s_nsev; i++) {
        readable += s_sev[i].ev == GIII_SOCK_EV_READABLE;
    }
    CHECK(readable == 1);
    char buf[64];
    CHECK(giii_net_recv(&s_net, s_a, h, buf, sizeof(buf)) == 40);
    CHECK(giii_net_sock(&s_net, h)->received == 40 && giii_net_sock(&s_net, h)->sent == 10);
    /* peer closes */
    s_fs[be].st |= GIII_SOCK_ST_CLOSED;
    giii_net_tick(&s_net, s_fake.now_us);
    CHECK(s_sev[s_nsev - 1].ev == GIII_SOCK_EV_CLOSED && giii_net_sock(&s_net, h) == NULL);
    /* connect timeout */
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TCP, "slow.example", 80, 500, &h, why,
                        sizeof(why)) == GIII_OK);
    s_fake.now_us += 600000;
    giii_net_tick(&s_net, s_fake.now_us);
    CHECK(s_sev[s_nsev - 1].ev == GIII_SOCK_EV_ERROR && s_sev[s_nsev - 1].err == GIII_ERR_TIMEOUT);
    CHECK(giii_net_close(&s_net, s_a, h) == GIII_ERR_STALE_HANDLE);
    /* revoke: sockets fail with DENIED, the app is told */
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TCP, "example.org", 80, 0, &h, why, sizeof(why)) ==
          GIII_OK);
    giii_sup_revoke(&s_sup, s_a, GIII_PERM_NETWORK);
    CHECK(s_sev[s_nsev - 1].ev == GIII_SOCK_EV_ERROR && s_sev[s_nsev - 1].err == GIII_ERR_DENIED);
    /* crash: everything closed, nothing delivered to the dead app */
    CHECK(giii_net_open(&s_net, s_b, GIII_SOCK_TCP, "example.org", 80, 0, &h, why, sizeof(why)) ==
          GIII_OK);
    CHECK(giii_net_open(&s_net, s_b, GIII_SOCK_UDP, "10.0.0.2", 7000, 0, &h2, why, sizeof(why)) ==
          GIII_OK);
    int closes = s_closes;
    int events = s_nsev;
    giii_sup_fault(&s_sup, s_b, GIII_ERR_CORRUPT);
    CHECK(s_closes == closes + 2 && s_nsev == events);
    /* link loss */
    giii_sup_grant(&s_sup, s_a, GIII_PERM_NETWORK);
    CHECK(giii_net_open(&s_net, s_a, GIII_SOCK_TCP, "example.org", 80, 0, &h, why, sizeof(why)) ==
          GIII_OK);
    giii_net_link_down(&s_net);
    CHECK(s_sev[s_nsev - 1].err == GIII_ERR_UNAVAILABLE);
}

/* --- BLE ----------------------------------------------------------------------------------- */

static int s_scan_on, s_scan_active, s_scan_calls, s_adv_on, s_ble_disc, s_applied, s_notifies;
static int s_pair_replies, s_pair_accept, s_confirms, s_gattc_calls;
static uint16_t s_last_disc;

static giii_err_t b_scan(void *c, bool on, bool active)
{
    (void)c;
    s_scan_on = on;
    s_scan_active = active;
    s_scan_calls++;
    return GIII_OK;
}
static giii_err_t b_adv(void *c, uint8_t set, bool on, const uint8_t *d, uint8_t l,
                        const uint8_t *r, uint8_t rl, uint16_t iv, bool conn)
{
    (void)c;
    (void)set;
    (void)d;
    (void)l;
    (void)r;
    (void)rl;
    (void)iv;
    (void)conn;
    s_adv_on += on ? 1 : -1;
    return GIII_OK;
}
static giii_err_t b_connect(void *c, const giii_ble_addr_t *p)
{
    (void)c;
    (void)p;
    return GIII_OK;
}
static giii_err_t b_disconnect(void *c, uint16_t conn)
{
    (void)c;
    s_ble_disc++;
    s_last_disc = conn;
    return GIII_OK;
}
static giii_err_t b_pair(void *c, uint16_t conn, bool accept)
{
    (void)c;
    (void)conn;
    s_pair_replies++;
    s_pair_accept = accept;
    return GIII_OK;
}
static giii_err_t b_apply(void *c, const giii_ble_t *b)
{
    (void)c;
    (void)b;
    s_applied++;
    return GIII_OK;
}
static giii_err_t b_notify(void *c, uint16_t conn, uint16_t attr, const uint8_t *d, uint16_t len,
                           bool ind)
{
    (void)c;
    (void)conn;
    (void)attr;
    (void)d;
    (void)len;
    (void)ind;
    s_notifies++;
    return GIII_OK;
}
static giii_err_t b_gattc(void *c, uint8_t op, uint16_t conn, uint16_t attr, const uint8_t *d,
                          uint16_t len, uint16_t req)
{
    (void)c;
    (void)op;
    (void)conn;
    (void)attr;
    (void)d;
    (void)len;
    (void)req;
    s_gattc_calls++;
    return GIII_OK;
}

typedef struct {
    giii_owner_t owner;
    giii_ble_event_t ev;
    uint8_t data[32];
} bev_t;

static bev_t s_bev[64];
static int s_nbev;

static void on_ble(void *ctx, giii_owner_t owner, const giii_ble_event_t *ev)
{
    (void)ctx;
    if (s_nbev < 64) {
        s_bev[s_nbev].owner = owner;
        s_bev[s_nbev].ev = *ev;
        if (ev->data != NULL && ev->len <= 32) {
            memcpy(s_bev[s_nbev].data, ev->data, ev->len);
        }
        s_nbev++;
    }
}

static void on_confirm(void *ctx, uint16_t conn, const giii_ble_addr_t *peer, uint32_t passkey)
{
    (void)ctx;
    (void)conn;
    (void)peer;
    (void)passkey;
    s_confirms++;
}

static int count_ev(giii_owner_t owner, uint8_t type)
{
    int n = 0;
    for (int i = 0; i < s_nbev; i++) {
        n += s_bev[i].owner == owner && s_bev[i].ev.type == type;
    }
    return n;
}

static giii_ble_t s_ble;

static void ble_setup(bool dynamic, bool ui)
{
    sup_setup();
    s_scan_on = s_scan_active = s_scan_calls = s_adv_on = s_ble_disc = s_applied = s_notifies = 0;
    s_pair_replies = s_pair_accept = s_confirms = s_gattc_calls = 0;
    s_nbev = 0;
    giii_ble_config_t cfg = {
        .backend = {.scan = b_scan,
                    .adv = b_adv,
                    .connect = b_connect,
                    .disconnect = b_disconnect,
                    .pair_reply = b_pair,
                    .gatts_apply = b_apply,
                    .notify = b_notify,
                    .gattc = b_gattc},
        .caps = {.le = true,
                 .classic = true, /* a backend cannot claim what the radio lacks */
                 .central = true,
                 .peripheral = true,
                 .gatt_client = true,
                 .gatt_server = true,
                 .dynamic_gatt = dynamic,
                 .max_connections = 2,
                 .max_adv_sets = 1,
                 .max_mtu = 247,
                 .stack = "fake"},
        .sup = &s_sup,
        .deliver = on_ble,
        .confirm_pairing = ui ? on_confirm : NULL,
    };
    CHECK(giii_ble_init(&s_ble, &cfg) == GIII_OK);
    CHECK(giii_ble_attach(&s_ble) == GIII_OK);
}

static void test_ble_caps_and_adv_parse(void)
{
    ble_setup(false, true);
    CHECK(!s_ble.caps.classic && !s_ble.caps.le_audio);
    CHECK_CONTAINS(giii_ble_unsupported_reason(GIII_BT_CLASSIC_A2DP), "Low Energy only");
    CHECK_CONTAINS(giii_ble_unsupported_reason(GIII_BT_LE_AUDIO), "LE Audio");
    const uint8_t ad[] = {0x02, 0x01, 0x06, 0x05, 0x03, 0x0F, 0x18, 0x0A, 0x18, 0x06,
                          0x09, 'P',  'o',  'c',  'k',  'y',  0x03, 0xFF, 0x59, 0x00};
    giii_ble_adv_fields_t f;
    CHECK(giii_ble_adv_parse(ad, sizeof(ad), &f) == GIII_OK);
    CHECK(strcmp(f.name, "Pocky") == 0 && f.n16 == 2 && f.uuid16[0] == 0x180F &&
          f.has_manufacturer && f.company == 0x0059);
    const uint8_t bad[] = {0x05, 0x09, 'a'};
    CHECK(giii_ble_adv_parse(bad, sizeof(bad), &f) == GIII_ERR_CORRUPT);
    for (size_t n = 0; n <= sizeof(ad); n++) {
        (void)giii_ble_adv_parse(ad, (uint8_t)n, &f); /* truncations never overread */
    }
}

static void test_ble_scan_multiplexing(void)
{
    ble_setup(false, true);
    giii_ble_filter_t fa = {.rssi_min = -127, .uuid16 = 0x180D}; /* heart rate */
    giii_ble_filter_t fb = {.rssi_min = -60, .active = true};
    (void)snprintf(fb.name_prefix, sizeof(fb.name_prefix), "MIDI");
    uint16_t sa, sb;
    CHECK(giii_ble_scan_start(&s_ble, s_a, &fa, &sa) == GIII_OK);
    CHECK(s_scan_on && !s_scan_active && s_scan_calls == 1);
    CHECK(giii_ble_scan_start(&s_ble, s_b, &fb, &sb) == GIII_OK);
    CHECK(s_scan_on && s_scan_active); /* one radio scan, union of the needs */
    giii_ble_adv_report_t hr = {.rssi = -80, .len = 4, .data = {0x03, 0x03, 0x0D, 0x18}};
    giii_ble_adv_report_t midi = {
        .rssi = -50, .len = 7, .data = {0x06, 0x09, 'M', 'I', 'D', 'I', '1'}};
    giii_ble_adv_report_t far = midi;
    far.rssi = -90;
    giii_ble_adv_report_t junk = {.rssi = -10, .len = 3, .data = {0x09, 0x09, 'x'}};
    giii_ble_on_adv(&s_ble, &hr);
    giii_ble_on_adv(&s_ble, &midi);
    giii_ble_on_adv(&s_ble, &far);
    giii_ble_on_adv(&s_ble, &junk);
    CHECK(count_ev(s_a, GIII_BLE_EV_ADV) == 1 && count_ev(s_b, GIII_BLE_EV_ADV) == 1);
    CHECK(s_ble.reports == 4 && s_ble.reports_delivered == 2);
    CHECK(giii_ble_scan_stop(&s_ble, s_a, sb) == GIII_ERR_STALE_HANDLE); /* not a's */
    CHECK(giii_ble_scan_stop(&s_ble, s_b, sb) == GIII_OK);
    CHECK(s_scan_on && !s_scan_active);
    giii_sup_revoke(&s_sup, s_a, GIII_PERM_BLUETOOTH);
    CHECK(!s_scan_on); /* revoke stops the scan */
    uint16_t x;
    CHECK(giii_ble_scan_start(&s_ble, s_a, &fa, &x) == GIII_ERR_DENIED);
}

static const giii_ble_addr_t k_phone = {{1, 2, 3, 4, 5, 6}, 1};
static const giii_ble_addr_t k_keys = {{9, 9, 9, 9, 9, 9}, 0};

static void test_ble_advertise_connect_and_pair(void)
{
    ble_setup(false, true);
    const uint8_t ad[] = {0x02, 0x01, 0x06, 0x04, 0x09, 'G', 'i', 'i'};
    char why[96];
    uint16_t adv;
    CHECK(giii_ble_adv_start(&s_ble, s_a, ad, sizeof(ad), NULL, 0, 100, true, &adv, why,
                             sizeof(why)) == GIII_OK);
    uint16_t adv2;
    CHECK(giii_ble_adv_start(&s_ble, s_b, ad, sizeof(ad), NULL, 0, 100, true, &adv2, why,
                             sizeof(why)) == GIII_ERR_BUSY);
    CHECK_CONTAINS(why, "advertising set");
    const uint8_t badad[] = {0x09, 0x09, 'x'};
    CHECK(giii_ble_adv_start(&s_ble, s_b, badad, sizeof(badad), NULL, 0, 100, true, &adv2, why,
                             sizeof(why)) == GIII_ERR_INVALID_ARG);
    /* a phone answers a's advertisement: the link is a's */
    giii_ble_on_connected(&s_ble, 11, &k_phone, false, 0);
    CHECK(count_ev(s_a, GIII_BLE_EV_CONNECTED) == 1 && !s_ble.adv[0].used);
    CHECK(giii_ble_disconnect(&s_ble, s_b, 11) == GIII_ERR_DENIED);
    /* new device: the owner must approve */
    giii_ble_on_pair_request(&s_ble, 11, 123456);
    CHECK(s_confirms == 1 && s_pair_replies == 0);
    CHECK(giii_ble_pair_reply(&s_ble, 11, true) == GIII_OK && s_pair_accept);
    giii_ble_on_encrypted(&s_ble, 11, true);
    CHECK(giii_ble_bonded(&s_ble, &k_phone));
    giii_ble_on_disconnected(&s_ble, 11, GIII_ERR_IO);
    CHECK(count_ev(s_a, GIII_BLE_EV_DISCONNECTED) == 1);
    /* the bonded phone comes back: no question this time */
    CHECK(giii_ble_adv_start(&s_ble, s_a, ad, sizeof(ad), NULL, 0, 100, true, &adv, why,
                             sizeof(why)) == GIII_OK);
    giii_ble_on_connected(&s_ble, 12, &k_phone, false, 0);
    giii_ble_on_pair_request(&s_ble, 12, 0);
    CHECK(s_confirms == 1 && s_pair_replies == 2 && s_pair_accept);
    /* central: b connects to a keyboard */
    CHECK(giii_ble_connect(&s_ble, s_b, &k_keys, why, sizeof(why)) == GIII_OK);
    giii_ble_on_connected(&s_ble, 13, &k_keys, true, 0);
    CHECK(count_ev(s_b, GIII_BLE_EV_CONNECTED) == 1);
    CHECK(giii_ble_connect(&s_ble, s_b, &k_phone, why, sizeof(why)) == GIII_ERR_BUSY);
    /* nobody asked for this one */
    giii_ble_on_connected(&s_ble, 14, &k_phone, true, 0);
    CHECK(s_last_disc == 14);
    CHECK(giii_ble_forget(&s_ble, &k_phone) == GIII_OK && !giii_ble_bonded(&s_ble, &k_phone));
    /* without a UI nothing is paired silently */
    ble_setup(false, false);
    CHECK(giii_ble_connect(&s_ble, s_b, &k_keys, why, sizeof(why)) == GIII_OK);
    giii_ble_on_connected(&s_ble, 20, &k_keys, true, 0);
    giii_ble_on_pair_request(&s_ble, 20, 0);
    CHECK(s_pair_replies == 1 && !s_pair_accept);
}

static giii_gatt_svc_def_t sensor_service(void)
{
    giii_gatt_svc_def_t d;
    memset(&d, 0, sizeof(d));
    for (int i = 0; i < 16; i++) {
        d.uuid.uuid[i] = (uint8_t)(0xA0 + i);
    }
    d.nchars = 2;
    d.chars[0].uuid.is16 = true;
    d.chars[0].uuid.uuid16 = 0x2A6E;
    d.chars[0].props = GIII_GATT_READ | GIII_GATT_NOTIFY;
    d.chars[0].max_len = 20;
    d.chars[1].uuid.is16 = true;
    d.chars[1].uuid.uuid16 = 0x2A6F;
    d.chars[1].props = GIII_GATT_WRITE | GIII_GATT_ENCRYPTED;
    d.chars[1].max_len = 8;
    return d;
}

static void test_ble_gatt_server(void)
{
    ble_setup(false, true);
    char why[96];
    giii_gatt_svc_def_t d = sensor_service();
    giii_gatt_svc_def_t bat;
    memset(&bat, 0, sizeof(bat));
    bat.uuid.is16 = true;
    bat.uuid.uuid16 = 0x180F;
    bat.nchars = 1;
    bat.chars[0] = d.chars[0];
    uint16_t svc, other;
    CHECK(giii_ble_gatt_add(&s_ble, s_a, &bat, &other, why, sizeof(why)) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "provided by the OS");
    CHECK(giii_ble_gatt_add(&s_ble, s_a, &d, &svc, why, sizeof(why)) == GIII_OK);
    CHECK(giii_ble_gatt_add(&s_ble, s_b, &d, &other, why, sizeof(why)) == GIII_ERR_EXISTS);
    giii_gatt_svc_def_t bad = d;
    bad.uuid.uuid[0] = 1;
    bad.chars[0].props = GIII_GATT_ENCRYPTED; /* no access at all */
    CHECK(giii_ble_gatt_add(&s_ble, s_b, &bad, &other, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    bad = d;
    bad.uuid.uuid[0] = 2;
    bad.chars[1] = bad.chars[0];
    CHECK(giii_ble_gatt_add(&s_ble, s_b, &bad, &other, why, sizeof(why)) == GIII_ERR_INVALID_ARG);

    CHECK(giii_ble_gatt_apply(&s_ble, false) == GIII_OK && s_applied == 1);
    CHECK(count_ev(s_a, GIII_BLE_EV_SERVICES) == 1);
    uint16_t val = giii_ble_attr(&s_ble, svc, 0);
    uint16_t ctl = giii_ble_attr(&s_ble, svc, 1);
    CHECK(val != 0 && ctl == val + 1);

    giii_ble_on_connected(&s_ble, 30, &k_phone, false, 0); /* not via adv: dropped */
    const uint8_t ad[] = {0x02, 0x01, 0x06};
    uint16_t adv;
    giii_ble_adv_start(&s_ble, s_a, ad, sizeof(ad), NULL, 0, 100, true, &adv, why, sizeof(why));
    giii_ble_on_connected(&s_ble, 31, &k_phone, false, 0);
    giii_ble_on_mtu(&s_ble, 31, 27);
    const uint8_t temp[2] = {0x10, 0x09};
    CHECK(giii_ble_set_value(&s_ble, s_a, svc, 0, temp, 2) == GIII_OK);
    CHECK(giii_ble_set_value(&s_ble, s_b, svc, 0, temp, 2) == GIII_ERR_STALE_HANDLE);
    uint8_t out[8];
    CHECK(giii_ble_on_read(&s_ble, 31, val, out, sizeof(out)) == 2 && out[1] == 0x09);
    CHECK(giii_ble_on_read(&s_ble, 31, ctl, out, sizeof(out)) == -0x02);
    CHECK(giii_ble_on_read(&s_ble, 31, 999, out, sizeof(out)) == -0x01);
    /* encrypted characteristic before pairing */
    const uint8_t cmd[3] = {1, 2, 3};
    CHECK(giii_ble_on_write(&s_ble, 31, ctl, cmd, 3) == 0x0F);
    giii_ble_on_encrypted(&s_ble, 31, false);
    CHECK(giii_ble_on_write(&s_ble, 31, ctl, cmd, 3) == 0);
    CHECK(count_ev(s_a, GIII_BLE_EV_WRITE) == 1 && s_bev[s_nbev - 1].data[2] == 3 &&
          s_bev[s_nbev - 1].ev.chr == 1);
    uint8_t longw[9] = {0};
    CHECK(giii_ble_on_write(&s_ble, 31, ctl, longw, 9) == 0x0D);
    CHECK(giii_ble_on_write(&s_ble, 31, val, cmd, 1) == 0x03);
    /* notifications only reach subscribers and fit the link */
    CHECK(giii_ble_notify(&s_ble, s_a, svc, 0, 0xFFFF, temp, 2) == GIII_ERR_NOT_FOUND);
    giii_ble_on_subscribe(&s_ble, 31, val, 1);
    CHECK(giii_ble_notify(&s_ble, s_a, svc, 0, 0xFFFF, temp, 2) == GIII_OK && s_notifies == 1);
    uint8_t big[30] = {0};
    CHECK(giii_ble_notify(&s_ble, s_a, svc, 0, 31, big, 25) == GIII_ERR_OVERFLOW); /* MTU 27 */
    CHECK(giii_ble_notify(&s_ble, s_a, svc, 1, 31, temp, 2) == GIII_ERR_DENIED);
    CHECK(giii_ble_notify(&s_ble, s_b, svc, 0, 31, temp, 2) == GIII_ERR_STALE_HANDLE);

    /* changing the table with a link up on a static stack: wait, or reconnect on request */
    giii_gatt_svc_def_t d2 = sensor_service();
    d2.uuid.uuid[0] = 0x55;
    uint16_t svc2;
    CHECK(giii_ble_gatt_add(&s_ble, s_b, &d2, &svc2, why, sizeof(why)) == GIII_OK);
    CHECK(giii_ble_gatt_apply(&s_ble, false) == GIII_ERR_AGAIN);
    CHECK(giii_ble_gatt_apply(&s_ble, true) == GIII_OK && s_applied == 2);
    CHECK(count_ev(s_a, GIII_BLE_EV_DISCONNECTED) == 1);
    CHECK(s_bev[s_nbev - 2].ev.err == GIII_ERR_CANCELLED ||
          count_ev(s_b, GIII_BLE_EV_SERVICES) == 1);
    CHECK(giii_ble_attr(&s_ble, svc2, 0) > ctl); /* attribute ids are never reused */

    /* app exit: services leave the table */
    giii_sup_fault(&s_sup, s_b, GIII_ERR_CORRUPT);
    CHECK(s_applied == 3 && giii_ble_attr(&s_ble, svc2, 0) == 0);
}

static void test_ble_gatt_client_and_exit(void)
{
    ble_setup(true, true);
    char why[96];
    CHECK(giii_ble_connect(&s_ble, s_a, &k_keys, why, sizeof(why)) == GIII_OK);
    giii_ble_on_connected(&s_ble, 40, &k_keys, true, 0);
    uint16_t req;
    CHECK(giii_ble_gattc(&s_ble, s_b, GIII_GATTC_READ, 40, 3, NULL, 0, &req) == GIII_ERR_DENIED);
    CHECK(giii_ble_gattc(&s_ble, s_a, GIII_GATTC_READ, 40, 3, NULL, 0, &req) == GIII_OK);
    uint8_t w[30] = {0};
    CHECK(giii_ble_gattc(&s_ble, s_a, GIII_GATTC_WRITE, 40, 3, w, 30, NULL) == GIII_ERR_OVERFLOW);
    const uint8_t v[1] = {77};
    giii_ble_on_gattc_result(&s_ble, req, GIII_OK, v, 1);
    CHECK(count_ev(s_a, GIII_BLE_EV_GATTC) == 1 && s_bev[s_nbev - 1].data[0] == 77);
    giii_ble_on_gattc_result(&s_ble, req, GIII_OK, v, 1); /* late duplicate: dropped */
    CHECK(count_ev(s_a, GIII_BLE_EV_GATTC) == 1);
    CHECK(giii_ble_gattc(&s_ble, s_a, GIII_GATTC_SUBSCRIBE, 40, 4, NULL, 0, &req) == GIII_OK);
    giii_ble_on_notification(&s_ble, 40, 4, v, 1);
    CHECK(count_ev(s_a, GIII_BLE_EV_NOTIFIED) == 1);
    /* disconnect cancels outstanding requests */
    giii_ble_on_disconnected(&s_ble, 40, GIII_ERR_IO);
    CHECK(count_ev(s_a, GIII_BLE_EV_GATTC) == 2 && s_bev[s_nbev - 2].ev.err == GIII_ERR_CANCELLED);
    /* exit with a scan, an advertisement, a link and a service */
    giii_ble_filter_t f = {.rssi_min = -127};
    uint16_t sc, adv, svc;
    giii_ble_scan_start(&s_ble, s_b, &f, &sc);
    const uint8_t ad[] = {0x02, 0x01, 0x06};
    giii_ble_adv_start(&s_ble, s_b, ad, sizeof(ad), NULL, 0, 100, true, &adv, why, sizeof(why));
    giii_ble_connect(&s_ble, s_b, &k_keys, why, sizeof(why));
    giii_ble_on_connected(&s_ble, 41, &k_keys, true, 0);
    giii_gatt_svc_def_t d = sensor_service();
    giii_ble_gatt_add(&s_ble, s_b, &d, &svc, why, sizeof(why));
    giii_ble_gatt_apply(&s_ble, false); /* dynamic stack: applied with the link up */
    CHECK(giii_ble_attr(&s_ble, svc, 0) != 0);
    int disc = s_ble_disc;
    giii_sup_fault(&s_sup, s_b, GIII_ERR_CORRUPT);
    CHECK(!s_scan_on && s_adv_on == 0 && s_ble_disc == disc + 1 && s_last_disc == 41);
    CHECK(giii_ble_attr(&s_ble, svc, 0) == 0);
    int events = s_nbev;
    giii_ble_on_disconnected(&s_ble, 41, GIII_ERR_CANCELLED);
    CHECK(s_nbev == events); /* nothing to the dead app */
}

/* --- BLE-MIDI ---------------------------------------------------------------------------- */

typedef struct {
    uint16_t ts;
    uint8_t msg[GIII_BLEMIDI_SYSEX_MAX];
    size_t len;
} mrec_t;

static mrec_t s_m[64];
static int s_nm;

static void on_midi(void *ctx, uint16_t ts, const uint8_t *msg, size_t len)
{
    (void)ctx;
    if (s_nm < 64) {
        s_m[s_nm].ts = ts;
        memcpy(s_m[s_nm].msg, msg, len);
        s_m[s_nm].len = len;
        s_nm++;
    }
}

static void test_blemidi(void)
{
    giii_blemidi_enc_t e;
    giii_blemidi_enc_init(&e, 23);
    const uint8_t on[] = {0x90, 60, 100};
    const uint8_t off[] = {0x80, 60, 0};
    const uint8_t clock[] = {0xF8};
    CHECK(giii_blemidi_add(&e, 1000, on, 3) == GIII_OK);
    CHECK(giii_blemidi_add(&e, 1005, clock, 1) == GIII_OK);
    CHECK(giii_blemidi_add(&e, 1010, off, 3) == GIII_OK);
    const uint8_t badmsg[] = {0x90, 200, 1};
    CHECK(giii_blemidi_add(&e, 1010, badmsg, 3) == GIII_ERR_INVALID_ARG);
    CHECK(giii_blemidi_add(&e, 1010, on, 2) == GIII_ERR_INVALID_ARG);
    uint8_t pkt[256];
    uint16_t n = giii_blemidi_take(&e, pkt, sizeof(pkt));
    CHECK(n == 1 + 4 + 2 + 4 && pkt[0] == (0x80 | (1000 >> 7)) && pkt[1] == (0x80 | (1000 & 0x7F)));
    giii_blemidi_dec_t d;
    giii_blemidi_dec_init(&d);
    s_nm = 0;
    CHECK(giii_blemidi_decode(&d, pkt, n, on_midi, NULL) == GIII_OK);
    CHECK(s_nm == 3 && s_m[0].ts == 1000 && s_m[1].len == 1 && s_m[1].msg[0] == 0xF8 &&
          s_m[2].ts == 1010 && memcmp(s_m[2].msg, off, 3) == 0);

    /* running status, with and without timestamp bytes (as other devices send it) */
    const uint8_t rs[] = {0x80, 0x81, 0x90, 60, 100, 61, 100, 0x85, 62, 100};
    s_nm = 0;
    CHECK(giii_blemidi_decode(&d, rs, sizeof(rs), on_midi, NULL) == GIII_OK);
    CHECK(s_nm == 3 && s_m[1].msg[0] == 0x90 && s_m[1].msg[1] == 61 && s_m[1].ts == 1 &&
          s_m[2].msg[1] == 62 && s_m[2].ts == 5);
    /* timestamp low part wraps inside a packet */
    const uint8_t wrap[] = {0x81, 0xFE, 0xC0, 5, 0x82, 0xC0, 6};
    s_nm = 0;
    CHECK(giii_blemidi_decode(&d, wrap, sizeof(wrap), on_midi, NULL) == GIII_OK);
    CHECK(s_nm == 2 && s_m[0].ts == ((1 << 7) | 0x7E) && s_m[1].ts == ((2 << 7) | 2));

    /* SysEx over two packets with a real-time byte in the middle */
    const uint8_t p1[] = {0x80, 0x80, 0xF0, 0x7D, 1, 2, 3};
    const uint8_t p2[] = {0x80, 4, 5, 0x81, 0xF8, 6, 0x82, 0xF7};
    s_nm = 0;
    CHECK(giii_blemidi_decode(&d, p1, sizeof(p1), on_midi, NULL) == GIII_OK && s_nm == 0);
    CHECK(giii_blemidi_decode(&d, p2, sizeof(p2), on_midi, NULL) == GIII_ERR_CORRUPT || s_nm >= 1);
    /* (a data byte right after a real-time timestamp is not allowed: decoder resyncs) */
    const uint8_t p2ok[] = {0x80, 4, 5, 0x81, 0xF8, 0x82, 0xF7};
    giii_blemidi_dec_init(&d);
    s_nm = 0;
    giii_blemidi_decode(&d, p1, sizeof(p1), on_midi, NULL);
    CHECK(giii_blemidi_decode(&d, p2ok, sizeof(p2ok), on_midi, NULL) == GIII_OK);
    CHECK(s_nm == 2 && s_m[0].msg[0] == 0xF8 && s_m[1].len == 8 && s_m[1].msg[0] == 0xF0 &&
          s_m[1].msg[5] == 4 && s_m[1].msg[7] == 0xF7);

    /* malformed packets are counted, never crash */
    const uint8_t m1[] = {0x00, 0x90};
    const uint8_t m2[] = {0x80, 0x80};
    const uint8_t m3[] = {0x80, 60};
    const uint8_t m4[] = {0x80, 0x80, 0x90, 60};
    uint32_t before = d.malformed;
    CHECK(giii_blemidi_decode(&d, m1, 2, on_midi, NULL) == GIII_ERR_CORRUPT);
    CHECK(giii_blemidi_decode(&d, m2, 2, on_midi, NULL) == GIII_ERR_CORRUPT);
    giii_blemidi_dec_init(&d);
    CHECK(giii_blemidi_decode(&d, m3, 2, on_midi, NULL) == GIII_ERR_CORRUPT);
    CHECK(giii_blemidi_decode(&d, m4, 4, on_midi, NULL) == GIII_ERR_CORRUPT);
    CHECK(d.malformed >= before + 2);

    /* packet limits */
    giii_blemidi_enc_init(&e, 23); /* 20 payload bytes */
    int added = 0;
    while (giii_blemidi_add(&e, 50, on, 3) == GIII_OK) {
        added++;
    }
    CHECK(added == 4); /* 1 + 4 * 4 = 17, a fifth would need 21 */
    CHECK(giii_blemidi_add(&e, 50 + 128, clock, 1) == GIII_ERR_OVERFLOW); /* new high part */
    uint8_t sx[30] = {0xF0};
    sx[29] = 0xF7;
    giii_blemidi_take(&e, pkt, sizeof(pkt));
    CHECK(giii_blemidi_add(&e, 0, sx, 30) == GIII_ERR_UNSUPPORTED);

    /* random round trips */
    uint32_t rng = 7;
    for (int round = 0; round < 500; round++) {
        giii_blemidi_enc_init(&e, 185);
        giii_blemidi_dec_init(&d);
        uint8_t sent[16][3];
        size_t lens[16];
        int count = 0;
        uint16_t ts = (uint16_t)(round * 37 % 8000);
        for (int k = 0; k < 16; k++) {
            rng = rng * 1103515245u + 12345u;
            uint8_t st = (uint8_t)(0x80 | ((rng >> 8) & 0x6F)); /* 0x80..0xEF */
            uint8_t msg[3] = {st, (uint8_t)((rng >> 16) & 0x7F), (uint8_t)((rng >> 24) & 0x7F)};
            size_t len = ((st & 0xF0) == 0xC0 || (st & 0xF0) == 0xD0) ? 2 : 3;
            if (giii_blemidi_add(&e, ts, msg, len) != GIII_OK) {
                break;
            }
            memcpy(sent[count], msg, 3);
            lens[count++] = len;
        }
        n = giii_blemidi_take(&e, pkt, sizeof(pkt));
        s_nm = 0;
        CHECK(giii_blemidi_decode(&d, pkt, n, on_midi, NULL) == GIII_OK);
        CHECK(s_nm == count);
        for (int k = 0; k < count && k < s_nm; k++) {
            CHECK(s_m[k].len == lens[k] && memcmp(s_m[k].msg, sent[k], lens[k]) == 0 &&
                  s_m[k].ts == (ts & 0x1FFF));
        }
    }
}

static void test_ble_profile_adapters(void)
{
    ble_setup(true, false);
    giii_ble_addr_t peer = {.addr = {1, 2, 3}};
    CHECK(giii_ble_connect(&s_ble, s_a, &peer, NULL, 0) == GIII_OK);
    giii_ble_on_connected(&s_ble, 22, &peer, true, 0);
    static giii_input_router_t router;
    giii_input_config_t input_cfg = {.platform = &s_plat};
    CHECK(giii_input_init(&router, &input_cfg) == GIII_OK);
    giii_input_set_focus(&router, s_a, s_app_a.id);
    /* Report ID 7 is in HOGP's Report Reference, absent from notification payload. */
    const uint8_t map[] = {0x05, 1, 0x09, 5, 0xa1, 1, 0x85, 7, 0x05, 9, 0x19, 1, 0x29, 2, 0x15, 0,
                           0x25, 1, 0x75, 1, 0x95, 2, 0x81, 2, 0x75, 6, 0x95, 1, 0x81, 1, 0xc0};
    static giii_ble_hid_t hid;
    char why[80];
    CHECK(giii_ble_hid_open(&hid, &s_ble, s_b, &router, 22, 30, 35, 7, "pad", map, sizeof(map), why,
                            sizeof(why)) == GIII_ERR_DENIED);
    CHECK(giii_ble_hid_open(&hid, &s_ble, s_a, &router, 22, 30, 35, 7, "pad", map, sizeof(map), why,
                            sizeof(why)) == GIII_OK);
    CHECK(s_gattc_calls == 1);
    uint8_t buttons = 3;
    giii_ble_event_t ev = {
        .type = GIII_BLE_EV_NOTIFIED, .conn = 22, .value = 30, .data = &buttons, .len = 1};
    CHECK(giii_ble_hid_event(&hid, &ev, 100) == GIII_OK);
    CHECK(hid.input.prev.buttons == 3);
    ev.value = 31;
    CHECK(giii_ble_hid_event(&hid, &ev, 200) == GIII_ERR_NOT_FOUND);
    ev.value = 30;
    ev.len = 0;
    ev.data = NULL;
    CHECK(giii_ble_hid_event(&hid, &ev, 200) == GIII_ERR_CORRUPT);
    giii_sup_revoke(&s_sup, s_a, GIII_PERM_BLUETOOTH);
    giii_ble_hid_poll(&hid);
    CHECK(!hid.open && hid.input.dev == 0);
    giii_sup_grant(&s_sup, s_a, GIII_PERM_BLUETOOTH);

    ble_setup(true, false);
    CHECK(giii_ble_connect(&s_ble, s_a, &peer, NULL, 0) == GIII_OK);
    giii_ble_on_connected(&s_ble, 22, &peer, true, 0);
    static giii_ble_midi_t midi;
    CHECK(giii_ble_midi_server(&midi, &s_ble, s_a, on_midi, NULL) == GIII_OK);
    CHECK(giii_ble_gatt_apply(&s_ble, false) == GIII_OK);
    giii_ble_on_subscribe(&s_ble, 22, giii_ble_attr(&s_ble, midi.service, 0), 1);
    uint8_t note[] = {0x90, 60, 100};
    CHECK(giii_ble_midi_send(&midi, 22, 44, note, sizeof(note)) == GIII_OK);
    CHECK(s_notifies == 1);
    uint8_t packet[] = {0x80, 0xac, 0x90, 60, 100};
    ev = (giii_ble_event_t){.type = GIII_BLE_EV_WRITE,
                            .handle = midi.service,
                            .conn = 22,
                            .data = packet,
                            .len = sizeof(packet)};
    s_nm = 0;
    CHECK(giii_ble_midi_event(&midi, &ev) == GIII_OK);
    CHECK(s_nm == 1 && s_m[0].ts == 44 && s_m[0].msg[1] == 60);
    /* Split SysEx from two links may not share decoder state. */
    giii_ble_addr_t other = {.addr = {4, 5, 6}};
    CHECK(giii_ble_connect(&s_ble, s_a, &other, NULL, 0) == GIII_OK);
    giii_ble_on_connected(&s_ble, 23, &other, true, 0);
    uint8_t first[] = {0x80, 0x81, 0xf0, 1};
    ev.data = first;
    ev.len = sizeof(first);
    CHECK(giii_ble_midi_event(&midi, &ev) == GIII_OK);
    uint8_t second[] = {0x80, 0x82, 0xf0, 2, 0x82, 0xf7};
    ev.conn = 23;
    ev.data = second;
    ev.len = sizeof(second);
    CHECK(giii_ble_midi_event(&midi, &ev) == GIII_OK);
    CHECK(s_nm == 2 && s_m[1].len == 3 && s_m[1].msg[1] == 2);
    ev.type = GIII_BLE_EV_DISCONNECTED;
    ev.conn = 22;
    CHECK(giii_ble_midi_event(&midi, &ev) == GIII_OK);
    CHECK(!midi.decoder[0].in_sysex);
    giii_ble_owner_exit(&s_ble, s_a);
    giii_ble_midi_poll(&midi);
    CHECK(!midi.open);

    ble_setup(true, false);
    CHECK(giii_ble_connect(&s_ble, s_a, &peer, NULL, 0) == GIII_OK);
    giii_ble_on_connect_failed(&s_ble, &peer, GIII_ERR_TIMEOUT);
    CHECK(count_ev(s_a, GIII_BLE_EV_DISCONNECTED) == 1);
    CHECK(giii_ble_connect(&s_ble, s_a, &peer, NULL, 0) == GIII_OK);
    giii_ble_on_connected(&s_ble, 22, &peer, true, 0);
    CHECK(giii_ble_midi_client(&midi, &s_ble, s_a, 22, 50, 55, on_midi, NULL) == GIII_OK);
    giii_ble_on_gattc_result(&s_ble, midi.request, GIII_OK, NULL, 0);
    CHECK(giii_ble_midi_send(&midi, 22, 1, note, sizeof(note)) == GIII_OK);
    CHECK(giii_ble_gattc(&s_ble, s_a, GIII_GATTC_DISCOVER_CHARS, 22, 1, NULL, 0, NULL) == GIII_OK);
    CHECK(giii_ble_gattc(&s_ble, s_a, GIII_GATTC_DISCOVER_DESCS, 22, 1, NULL, 0, NULL) == GIII_OK);
    giii_ble_on_disconnected(&s_ble, 22, GIII_ERR_UNAVAILABLE);
    giii_ble_midi_poll(&midi);
    CHECK(!midi.open);
}

static void test_ble_encrypted_notifications(void)
{
    ble_setup(true, false);
    giii_gatt_svc_def_t def = sensor_service();
    def.chars[0].props |= GIII_GATT_ENCRYPTED;
    uint16_t svc;
    CHECK(giii_ble_gatt_add(&s_ble, s_a, &def, &svc, NULL, 0) == GIII_OK);
    CHECK(giii_ble_gatt_apply(&s_ble, false) == GIII_OK);
    CHECK(giii_ble_connect(&s_ble, s_a, &k_phone, NULL, 0) == GIII_OK);
    giii_ble_on_connected(&s_ble, 22, &k_phone, true, 0);
    giii_ble_on_subscribe(&s_ble, 22, giii_ble_attr(&s_ble, svc, 0), 1);
    const uint8_t value[] = {1, 2};
    CHECK(giii_ble_notify(&s_ble, s_a, svc, 0, 22, value, sizeof(value)) == GIII_ERR_DENIED);
    CHECK(s_notifies == 0);
    giii_ble_on_encrypted(&s_ble, 22, false);
    CHECK(giii_ble_notify(&s_ble, s_a, svc, 0, 22, value, sizeof(value)) == GIII_OK);
    CHECK(s_notifies == 1);
}

int main(void)
{
    RUN(test_wifi_owner_scan);
    RUN(test_wifi_connect_priority_and_secrets);
    RUN(test_wifi_failures_and_retry);
    RUN(test_wifi_persistence);
    RUN(test_sockets_policy_and_limits);
    RUN(test_sockets_events_and_reclaim);
    RUN(test_ble_caps_and_adv_parse);
    RUN(test_ble_scan_multiplexing);
    RUN(test_ble_advertise_connect_and_pair);
    RUN(test_ble_gatt_server);
    RUN(test_ble_gatt_client_and_exit);
    RUN(test_blemidi);
    RUN(test_ble_profile_adapters);
    RUN(test_ble_encrypted_notifications);
    TEST_EXIT();
}
