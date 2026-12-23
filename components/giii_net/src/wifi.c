#include <stdio.h>
#include <string.h>

#include "giii/net/wifi.h"

#define SCAN_TIMEOUT_US (10 * 1000000LL)
#define ASSOC_TIMEOUT_US (15 * 1000000LL)
#define DHCP_TIMEOUT_US (10 * 1000000LL)
#define MAX_AUTH_FAILURES 3
#define BACKOFF_MAX_S 300

static void set_state(giii_wifi_t *w, uint8_t state, uint8_t reason)
{
    bool changed = w->state != state || w->reason != reason;
    w->state = state;
    w->reason = reason;
    if (changed && w->on_state != NULL) {
        w->on_state(w->state_ctx, state, reason);
    }
}

void giii_wifi_init(giii_wifi_t *w, const giii_wifi_backend_t *be)
{
    memset(w, 0, sizeof(*w));
    if (be != NULL) {
        w->be = *be;
    }
    w->current = -1;
    w->preferred = -1;
    w->ps = GIII_WIFI_PS_MIN;
    w->state = GIII_WIFI_OFF;
}

static bool valid_ssid(const char *s)
{
    size_t n = s != NULL ? strlen(s) : 0;
    return n >= 1 && n <= 32;
}

giii_err_t giii_wifi_add(giii_wifi_t *w, const char *ssid, const char *pass, int8_t priority,
                         bool hidden)
{
    if (!valid_ssid(ssid)) {
        return GIII_ERR_INVALID_ARG;
    }
    size_t pl = pass != NULL ? strlen(pass) : 0;
    if (pl != 0 && (pl < 8 || pl > 64)) {
        return GIII_ERR_INVALID_ARG; /* WPA2/3 passphrase: 8..63 chars or 64 hex digits */
    }
    int slot = -1;
    for (int i = 0; i < GIII_WIFI_MAX_NETWORKS; i++) {
        if (w->nets[i].used && strcmp(w->nets[i].ssid, ssid) == 0) {
            slot = i; /* update */
            break;
        }
        if (!w->nets[i].used && slot < 0) {
            slot = i;
        }
    }
    if (slot < 0) {
        return GIII_ERR_NO_SPACE;
    }
    giii_wifi_network_t *n = &w->nets[slot];
    memset(n, 0, sizeof(*n));
    n->used = true;
    (void)snprintf(n->ssid, sizeof(n->ssid), "%s", ssid);
    (void)snprintf(n->pass, sizeof(n->pass), "%s", pass != NULL ? pass : "");
    n->priority = priority;
    n->hidden = hidden;
    return GIII_OK;
}

giii_err_t giii_wifi_forget(giii_wifi_t *w, const char *ssid)
{
    for (int i = 0; i < GIII_WIFI_MAX_NETWORKS; i++) {
        if (w->nets[i].used && strcmp(w->nets[i].ssid, ssid) == 0) {
            if (w->current == i) {
                if (w->be.disconnect != NULL) {
                    (void)w->be.disconnect(w->be.ctx);
                }
                w->current = -1;
                w->ip = 0;
                set_state(w, GIII_WIFI_IDLE, GIII_WIFI_OK);
            }
            if (w->preferred == i)
                w->preferred = -1;
            memset(&w->nets[i], 0, sizeof(w->nets[i])); /* wipes the password too */
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

size_t giii_wifi_list(const giii_wifi_t *w, giii_wifi_network_info_t *out, size_t max)
{
    size_t n = 0;
    for (int i = 0; i < GIII_WIFI_MAX_NETWORKS && n < max; i++) {
        const giii_wifi_network_t *s = &w->nets[i];
        if (s->used) {
            giii_wifi_network_info_t *o = &out[n++];
            memset(o, 0, sizeof(*o));
            (void)snprintf(o->ssid, sizeof(o->ssid), "%s", s->ssid);
            o->has_password = s->pass[0] != '\0';
            o->priority = s->priority;
            o->hidden = s->hidden;
            o->auth_failed = s->failures > 0;
        }
    }
    return n;
}

static bool any_network(const giii_wifi_t *w)
{
    for (int i = 0; i < GIII_WIFI_MAX_NETWORKS; i++) {
        if (w->nets[i].used) {
            return true;
        }
    }
    return false;
}

giii_err_t giii_wifi_scan(giii_wifi_t *w, int64_t now)
{
    if (w == NULL)
        return GIII_ERR_INVALID_ARG;
    if (w->airplane)
        return GIII_ERR_DENIED;
    if (w->manual_scan || w->state == GIII_WIFI_SCANNING || w->state == GIII_WIFI_CONNECTING)
        return GIII_ERR_BUSY;
    if (w->be.scan == NULL)
        return GIII_ERR_UNSUPPORTED;
    if (w->state == GIII_WIFI_OFF) {
        if (w->be.radio == NULL)
            return GIII_ERR_UNSUPPORTED;
        giii_err_t err = w->be.radio(w->be.ctx, true);
        if (err != GIII_OK)
            return err;
        set_state(w, GIII_WIFI_IDLE, GIII_WIFI_NO_NETWORKS);
    }
    w->nseen = 0;
    w->scan_error = w->be.scan(w->be.ctx);
    if (w->scan_error != GIII_OK)
        return w->scan_error;
    w->manual_scan = true;
    w->scan_deadline_us = now + SCAN_TIMEOUT_US;
    return GIII_OK;
}

giii_err_t giii_wifi_scan_item(const giii_wifi_t *w, size_t index, giii_wifi_ap_t *out)
{
    if (w == NULL || out == NULL)
        return GIII_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (w->manual_scan || w->state == GIII_WIFI_SCANNING)
        return GIII_ERR_AGAIN;
    if (w->scan_error != GIII_OK)
        return w->scan_error;
    if (index >= w->nseen)
        return GIII_ERR_NOT_FOUND;
    *out = w->seen[index];
    return GIII_OK;
}

static void start_round(giii_wifi_t *w, int64_t now)
{
    w->tried = 0;
    w->current = -1;
    if (!any_network(w)) {
        set_state(w, GIII_WIFI_IDLE, GIII_WIFI_NO_NETWORKS);
        return;
    }
    w->scan_error = GIII_OK;
    w->deadline_us = now + SCAN_TIMEOUT_US;
    set_state(w, GIII_WIFI_SCANNING, GIII_WIFI_OK);
    if (w->be.scan != NULL && w->be.scan(w->be.ctx) == GIII_OK) {
        return;
    } else {
        giii_wifi_scan_done(w, NULL, 0, now);
    }
}

static void schedule_retry(giii_wifi_t *w, uint8_t reason, int64_t now)
{
    w->backoff_s = w->backoff_s == 0 ? 2 : w->backoff_s * 2;
    if (w->backoff_s > BACKOFF_MAX_S) {
        w->backoff_s = BACKOFF_MAX_S;
    }
    w->retry_at_us = now + (int64_t)w->backoff_s * 1000000;
    w->current = -1;
    set_state(w, GIII_WIFI_WAITING, reason);
}

giii_err_t giii_wifi_enable(giii_wifi_t *w, bool on, int64_t now)
{
    if (on && w->manual_scan)
        return GIII_ERR_BUSY;
    if (on && w->airplane) {
        set_state(w, GIII_WIFI_OFF, GIII_WIFI_AIRPLANE);
        return GIII_ERR_STATE;
    }
    if (w->be.radio != NULL) {
        giii_err_t err = w->be.radio(w->be.ctx, on);
        if (err != GIII_OK) {
            return err;
        }
    }
    if (!on) {
        w->preferred = -1;
        w->manual_scan = false;
        w->scan_error = GIII_ERR_CANCELLED;
        w->nseen = 0;
        w->current = -1;
        w->ip = 0;
        set_state(w, GIII_WIFI_OFF, GIII_WIFI_OK);
        return GIII_OK;
    }
    if (w->be.power_save != NULL) {
        (void)w->be.power_save(w->be.ctx, w->ps);
    }
    w->backoff_s = 0;
    start_round(w, now);
    return GIII_OK;
}

giii_err_t giii_wifi_connect_saved(giii_wifi_t *w, const char *ssid, int64_t now)
{
    if (w == NULL || !valid_ssid(ssid))
        return GIII_ERR_INVALID_ARG;
    if (w->manual_scan || w->state == GIII_WIFI_SCANNING || w->state == GIII_WIFI_CONNECTING)
        return GIII_ERR_BUSY;
    int selected = -1;
    for (int i = 0; i < GIII_WIFI_MAX_NETWORKS; i++) {
        if (w->nets[i].used && strcmp(w->nets[i].ssid, ssid) == 0)
            selected = i;
    }
    if (selected < 0)
        return GIII_ERR_NOT_FOUND;
    if ((w->state == GIII_WIFI_ONLINE || w->state == GIII_WIFI_LIMITED) &&
        w->be.disconnect != NULL) {
        giii_err_t err = w->be.disconnect(w->be.ctx);
        if (err != GIII_OK)
            return err;
    }
    w->airplane = false; /* explicit owner connect turns Wi-Fi back on */
    w->preferred = selected;
    w->nets[selected].failures = 0;
    w->current = -1;
    w->ip = 0;
    set_state(w, GIII_WIFI_IDLE, GIII_WIFI_OK);
    return giii_wifi_enable(w, true, now);
}

void giii_wifi_airplane(giii_wifi_t *w, bool on, int64_t now)
{
    w->airplane = on;
    if (on) {
        w->preferred = -1;
        w->manual_scan = false;
        w->scan_error = GIII_ERR_CANCELLED;
        w->nseen = 0;
        if (w->be.radio != NULL) {
            (void)w->be.radio(w->be.ctx, false);
        }
        w->current = -1;
        w->ip = 0;
        set_state(w, GIII_WIFI_OFF, GIII_WIFI_AIRPLANE);
    } else {
        (void)giii_wifi_enable(w, true, now);
    }
}

giii_err_t giii_wifi_power_save(giii_wifi_t *w, uint8_t mode)
{
    if (mode > GIII_WIFI_PS_MAX) {
        return GIII_ERR_INVALID_ARG;
    }
    w->ps = mode;
    if (w->state != GIII_WIFI_OFF && w->be.power_save != NULL) {
        return w->be.power_save(w->be.ctx, mode);
    }
    return GIII_OK;
}

static int8_t seen_rssi(const giii_wifi_t *w, const char *ssid)
{
    for (uint8_t i = 0; i < w->nseen; i++) {
        if (strcmp(w->seen[i].ssid, ssid) == 0) {
            return w->seen[i].rssi;
        }
    }
    return -128;
}

/* Next saved network to try this round: highest priority, then strongest signal. */
static int pick(const giii_wifi_t *w)
{
    int best = -1;
    for (int i = 0; i < GIII_WIFI_MAX_NETWORKS; i++) {
        const giii_wifi_network_t *n = &w->nets[i];
        if (w->preferred >= 0 && i != w->preferred) {
            continue; /* explicit owner choice must not silently join a different SSID */
        }
        if (!n->used || (w->tried & (1u << i)) || n->failures >= MAX_AUTH_FAILURES) {
            continue;
        }
        int8_t rssi = seen_rssi(w, n->ssid);
        if (rssi == -128 && !n->hidden) {
            continue;
        }
        if (i == w->preferred)
            return i;
        if (best < 0 || n->priority > w->nets[best].priority ||
            (n->priority == w->nets[best].priority && rssi > seen_rssi(w, w->nets[best].ssid))) {
            best = i;
        }
    }
    return best;
}

static bool try_next(giii_wifi_t *w, int64_t now)
{
    int i;
    while ((i = pick(w)) >= 0) {
        w->tried |= (uint8_t)(1u << i);
        if (w->be.connect != NULL &&
            w->be.connect(w->be.ctx, w->nets[i].ssid, w->nets[i].pass) == GIII_OK) {
            w->current = i;
            w->deadline_us = now + ASSOC_TIMEOUT_US;
            w->ip = 0;
            set_state(w, GIII_WIFI_CONNECTING, GIII_WIFI_OK);
            return true;
        }
    }
    return false;
}

static uint8_t no_candidate_reason(const giii_wifi_t *w)
{
    bool all_auth = true;
    bool any = false;
    for (int i = 0; i < GIII_WIFI_MAX_NETWORKS; i++) {
        if (w->nets[i].used) {
            any = true;
            all_auth = all_auth && w->nets[i].failures >= MAX_AUTH_FAILURES;
        }
    }
    if (!any) {
        return GIII_WIFI_NO_NETWORKS;
    }
    return all_auth ? GIII_WIFI_AUTH_FAILED : GIII_WIFI_NOT_FOUND;
}

void giii_wifi_scan_done(giii_wifi_t *w, const giii_wifi_ap_t *aps, size_t n, int64_t now)
{
    if (w->state == GIII_WIFI_OFF || (!w->manual_scan && w->state != GIII_WIFI_SCANNING)) {
        return;
    }
    w->nseen = 0;
    w->scan_error = GIII_OK;
    for (size_t i = 0; aps != NULL && i < n && w->nseen < GIII_WIFI_MAX_SCAN; i++) {
        if (aps[i].ssid[0] == '\0')
            continue;
        w->seen[w->nseen] = aps[i];
        w->seen[w->nseen].ssid[32] = '\0';
        w->nseen++;
    }
    if (w->manual_scan) {
        w->manual_scan = false;
        return;
    }
    if (!try_next(w, now)) {
        uint8_t r = no_candidate_reason(w);
        if (r == GIII_WIFI_NO_NETWORKS) {
            set_state(w, GIII_WIFI_IDLE, r);
        } else {
            schedule_retry(w, r, now);
        }
    }
}

void giii_wifi_scan_failed(giii_wifi_t *w, giii_err_t error, int64_t now)
{
    if (w == NULL || (!w->manual_scan && w->state != GIII_WIFI_SCANNING))
        return;
    giii_wifi_scan_done(w, NULL, 0, now);
    w->scan_error = error;
}

void giii_wifi_associated(giii_wifi_t *w, int64_t now)
{
    if (w->state == GIII_WIFI_CONNECTING) {
        w->deadline_us = -(now + DHCP_TIMEOUT_US); /* negative: waiting for DHCP */
    }
}

void giii_wifi_got_ip(giii_wifi_t *w, uint32_t ip, int64_t now)
{
    (void)now;
    if (w->state != GIII_WIFI_CONNECTING || w->current < 0) {
        return;
    }
    w->ip = ip;
    w->backoff_s = 0;
    w->nets[w->current].failures = 0;
    w->preferred = -1;
    w->connects++;
    set_state(w, GIII_WIFI_ONLINE, GIII_WIFI_OK);
}

void giii_wifi_probe(giii_wifi_t *w, uint8_t result, int64_t now)
{
    (void)now;
    if (w->state != GIII_WIFI_ONLINE && w->state != GIII_WIFI_LIMITED) {
        return;
    }
    if (result == GIII_WIFI_OK) {
        set_state(w, GIII_WIFI_ONLINE, GIII_WIFI_OK);
    } else if (result == GIII_WIFI_CAPTIVE || result == GIII_WIFI_DNS_FAILED) {
        set_state(w, GIII_WIFI_LIMITED, result);
    }
}

void giii_wifi_disconnected(giii_wifi_t *w, uint8_t reason, int64_t now)
{
    if (w->state == GIII_WIFI_OFF) {
        return;
    }
    if (w->state == GIII_WIFI_CONNECTING) {
        if (reason == GIII_WIFI_AUTH_FAILED && w->current >= 0) {
            w->nets[w->current].failures++;
        }
        w->current = -1;
        if (!try_next(w, now)) {
            schedule_retry(w, reason == GIII_WIFI_OK ? GIII_WIFI_LOST : reason, now);
        }
        return;
    }
    if (w->state == GIII_WIFI_ONLINE || w->state == GIII_WIFI_LIMITED) {
        w->drops++;
        w->ip = 0;
        w->backoff_s = 0;
        schedule_retry(w, GIII_WIFI_LOST, now); /* first retry after 2 s */
    }
}

void giii_wifi_tick(giii_wifi_t *w, int64_t now)
{
    if (w->manual_scan) {
        if (now >= w->scan_deadline_us)
            giii_wifi_scan_failed(w, GIII_ERR_TIMEOUT, now);
        else if (w->state != GIII_WIFI_CONNECTING)
            return;
    }
    switch (w->state) {
    case GIII_WIFI_SCANNING:
        if (now >= w->deadline_us) {
            giii_wifi_scan_failed(w, GIII_ERR_TIMEOUT, now);
        }
        break;
    case GIII_WIFI_CONNECTING: {
        bool dhcp = w->deadline_us < 0;
        int64_t deadline = dhcp ? -w->deadline_us : w->deadline_us;
        if (now >= deadline) {
            if (w->be.disconnect != NULL) {
                (void)w->be.disconnect(w->be.ctx);
            }
            giii_wifi_disconnected(w, dhcp ? GIII_WIFI_DHCP_TIMEOUT : GIII_WIFI_ASSOC_TIMEOUT, now);
        }
        break;
    }
    case GIII_WIFI_WAITING:
        if (now >= w->retry_at_us) {
            start_round(w, now);
        }
        break;
    default:
        break;
    }
}

bool giii_wifi_online(const giii_wifi_t *w)
{
    return w->state == GIII_WIFI_ONLINE;
}

const char *giii_wifi_state_name(uint8_t state)
{
    static const char *const k[] = {"off",    "idle",    "scanning", "connecting",
                                    "online", "limited", "waiting"};
    return state < sizeof(k) / sizeof(k[0]) ? k[state] : "?";
}

const char *giii_wifi_explain(uint8_t reason)
{
    static const char *const k[GIII_WIFI_REASON_COUNT] = {
        "connected",
        "no Wi-Fi network is saved: add one in Settings",
        "none of the saved networks is in range",
        "the network rejected the password: check it in Settings",
        "the access point did not answer",
        "connected, but no IP address was assigned (DHCP)",
        "the connection dropped; reconnecting",
        "connected, but names cannot be resolved (DNS)",
        "the network needs a sign-in page: use a phone or PC to sign in",
        "airplane mode is on",
    };
    return reason < GIII_WIFI_REASON_COUNT ? k[reason] : "unknown";
}

/* --- persistence ---------------------------------------------------------------- */

static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t) - (int32_t)(c & 1u));
        }
    }
    return ~c;
}

#define NET_BYTES (33 + 65 + 1 + 1)

size_t giii_wifi_save(const giii_wifi_t *w, uint8_t *buf, size_t cap)
{
    uint8_t n = 0;
    for (int i = 0; i < GIII_WIFI_MAX_NETWORKS; i++) {
        n = (uint8_t)(n + (w->nets[i].used ? 1 : 0));
    }
    size_t need = 4 + 1 + (size_t)n * NET_BYTES + 4;
    if (cap < need) {
        return 0;
    }
    static const uint8_t k_magic[4] = {'G', 'W', 'F', '1'};
    memcpy(buf, k_magic, 4);
    buf[4] = n;
    uint8_t *p = buf + 5;
    for (int i = 0; i < GIII_WIFI_MAX_NETWORKS; i++) {
        const giii_wifi_network_t *s = &w->nets[i];
        if (s->used) {
            memcpy(p, s->ssid, 33);
            memcpy(p + 33, s->pass, 65);
            p[98] = (uint8_t)s->priority;
            p[99] = s->hidden ? 1 : 0;
            p += NET_BYTES;
        }
    }
    uint32_t c = crc32(buf, (size_t)(p - buf));
    for (int k = 0; k < 4; k++) {
        *p++ = (uint8_t)(c >> (8 * k));
    }
    return (size_t)(p - buf);
}

giii_err_t giii_wifi_load(giii_wifi_t *w, const uint8_t *buf, size_t len)
{
    if (len < 9 || memcmp(buf, "GWF1", 4) != 0) {
        return GIII_ERR_CORRUPT;
    }
    uint8_t n = buf[4];
    if (n > GIII_WIFI_MAX_NETWORKS || len != 4 + 1 + (size_t)n * NET_BYTES + 4) {
        return GIII_ERR_CORRUPT;
    }
    uint32_t c = 0;
    for (int k = 0; k < 4; k++) {
        c |= (uint32_t)buf[len - 4 + (size_t)k] << (8 * k);
    }
    if (c != crc32(buf, len - 4)) {
        return GIII_ERR_CORRUPT;
    }
    const uint8_t *p = buf + 5;
    for (uint8_t i = 0; i < n; i++, p += NET_BYTES) {
        char ssid[33];
        char pass[65];
        memcpy(ssid, p, 33);
        memcpy(pass, p + 33, 65);
        ssid[32] = '\0';
        pass[64] = '\0';
        if (giii_wifi_add(w, ssid, pass, (int8_t)p[98], p[99] != 0) != GIII_OK) {
            return GIII_ERR_CORRUPT;
        }
    }
    return GIII_OK;
}
