#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/net/ble.h"

#define ATT_READ_NOT_PERMITTED 0x02
#define ATT_WRITE_NOT_PERMITTED 0x03
#define ATT_INVALID_HANDLE 0x01
#define ATT_INVALID_LENGTH 0x0D
#define ATT_INSUFFICIENT_ENC 0x0F
#define NO_CONN 0xFFFF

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

const char *giii_ble_unsupported_reason(uint8_t feature)
{
    switch (feature) {
    case GIII_BT_CLASSIC_SPP:
    case GIII_BT_CLASSIC_A2DP:
    case GIII_BT_CLASSIC_HFP:
    case GIII_BT_CLASSIC_HID:
        return "this device has Bluetooth Low Energy only; Bluetooth Classic devices (SPP serial, "
               "A2DP / HFP audio, Classic-only controllers) cannot connect to the built-in radio";
    case GIII_BT_LE_AUDIO:
        return "LE Audio (ISO channels) is not supported on the ESP32-S3; Bluetooth earphones "
               "cannot play audio from this device";
    default:
        return "not supported";
    }
}

/* --- advertising data ------------------------------------------------------------ */

giii_err_t giii_ble_adv_parse(const uint8_t *data, uint8_t len, giii_ble_adv_fields_t *out)
{
    memset(out, 0, sizeof(*out));
    if (len > 31) {
        return GIII_ERR_INVALID_ARG;
    }
    uint8_t i = 0;
    while (i < len) {
        uint8_t l = data[i];
        if (l == 0) {
            break; /* early terminator: the rest is padding */
        }
        if ((unsigned)i + 1 + l > len) {
            return GIII_ERR_CORRUPT;
        }
        uint8_t type = data[i + 1];
        const uint8_t *v = &data[i + 2];
        uint8_t vl = (uint8_t)(l - 1);
        switch (type) {
        case 0x08: /* shortened name */
        case 0x09: /* complete name */
            if (vl >= sizeof(out->name)) {
                vl = sizeof(out->name) - 1;
            }
            memcpy(out->name, v, vl);
            out->name[vl] = '\0';
            break;
        case 0x02: /* incomplete / complete 16-bit UUID lists */
        case 0x03:
            for (uint8_t k = 0; k + 1 < vl && out->n16 < 8; k = (uint8_t)(k + 2)) {
                out->uuid16[out->n16++] = (uint16_t)(v[k] | (v[k + 1] << 8));
            }
            break;
        case 0x06:
        case 0x07:
            for (uint8_t k = 0; k + 15 < vl && out->n128 < 2; k = (uint8_t)(k + 16)) {
                memcpy(out->uuid128[out->n128++], &v[k], 16);
            }
            break;
        case 0xFF:
            if (vl >= 2) {
                out->has_manufacturer = true;
                out->company = (uint16_t)(v[0] | (v[1] << 8));
            }
            break;
        default:
            break;
        }
        i = (uint8_t)(i + 1 + l);
    }
    return GIII_OK;
}

/* --- setup ------------------------------------------------------------------------- */

static void exit_hook(void *ctx, giii_owner_t owner)
{
    giii_ble_owner_exit(ctx, owner);
}

static void revoke_hook(void *ctx, giii_owner_t owner, uint32_t perms)
{
    if (perms & GIII_PERM_BLUETOOTH) {
        giii_ble_owner_exit(ctx, owner);
    }
}

static const giii_service_header_t k_ops = {.struct_size = sizeof(giii_service_header_t),
                                            .major = 1,
                                            .minor = 0,
                                            .maturity = GIII_MATURITY_EXPERIMENTAL};

giii_err_t giii_ble_init(giii_ble_t *b, const giii_ble_config_t *cfg)
{
    if (b == NULL || cfg == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(b, 0, sizeof(*b));
    b->be = cfg->backend;
    b->caps = cfg->caps;
    b->caps.classic = false;
    b->caps.le_audio = false;
    if (b->caps.max_connections == 0 || b->caps.max_connections > GIII_BLE_MAX_CONN) {
        b->caps.max_connections = GIII_BLE_MAX_CONN;
    }
    if (b->caps.max_adv_sets == 0 || b->caps.max_adv_sets > GIII_BLE_MAX_ADV) {
        b->caps.max_adv_sets = 1;
    }
    if (b->caps.max_mtu < 23) {
        b->caps.max_mtu = 23;
    }
    b->sup = cfg->sup;
    b->deliver = cfg->deliver;
    b->confirm_pairing = cfg->confirm_pairing;
    b->ctx = cfg->ctx;
    b->next_attr = 1;
    b->next_req = 1;
    return GIII_OK;
}

giii_err_t giii_ble_attach(giii_ble_t *b)
{
    if (b->sup == NULL) {
        return GIII_ERR_STATE;
    }
    giii_service_desc_t d = {.name = "giii.ble",
                             .ops = &k_ops,
                             .on_owner_exit = exit_hook,
                             .on_permission_revoked = revoke_hook,
                             .ctx = b};
    return giii_registry_add(&b->sup->services, &d);
}

static bool allowed(const giii_ble_t *b, giii_owner_t owner)
{
    return b->sup != NULL && giii_sup_has_perm(b->sup, owner, GIII_PERM_BLUETOOTH);
}

static void emit(giii_ble_t *b, giii_owner_t owner, const giii_ble_event_t *ev)
{
    if (b->deliver != NULL && owner != GIII_OWNER_NONE) {
        b->deliver(b->ctx, owner, ev);
    }
}

#define HANDLE(gen, idx) ((uint16_t)(((unsigned)(gen) << 8) | (unsigned)((idx) + 1)))
#define NEXT_GEN(g) ((uint8_t)((g) == 255 ? 1 : (g) + 1))

/* --- scanning ------------------------------------------------------------------------ */

static void rescan(giii_ble_t *b)
{
    bool any = false;
    bool active = false;
    for (int i = 0; i < GIII_BLE_MAX_SCANS; i++) {
        if (b->scans[i].used) {
            any = true;
            active = active || b->scans[i].f.active;
        }
    }
    if (any != b->scanning || (any && active != b->scanning_active)) {
        if (b->be.scan != NULL) {
            if (b->scanning && any) {
                (void)b->be.scan(b->be.ctx, false, false); /* restart with the new mode */
            }
            (void)b->be.scan(b->be.ctx, any, active);
        }
        b->scanning = any;
        b->scanning_active = active;
    }
}

giii_err_t giii_ble_scan_start(giii_ble_t *b, giii_owner_t owner, const giii_ble_filter_t *f,
                               uint16_t *out)
{
    if (!allowed(b, owner)) {
        return GIII_ERR_DENIED;
    }
    for (int i = 0; i < GIII_BLE_MAX_SCANS; i++) {
        giii_ble_scan_t *s = &b->scans[i];
        if (!s->used) {
            uint8_t gen = NEXT_GEN(s->gen);
            memset(s, 0, sizeof(*s));
            s->used = true;
            s->gen = gen;
            s->owner = owner;
            if (f != NULL) {
                s->f = *f;
                s->f.name_prefix[sizeof(s->f.name_prefix) - 1] = '\0';
            } else {
                s->f.rssi_min = -127;
            }
            *out = HANDLE(gen, i);
            rescan(b);
            return GIII_OK;
        }
    }
    return GIII_ERR_BUSY;
}

giii_err_t giii_ble_scan_stop(giii_ble_t *b, giii_owner_t owner, uint16_t scan)
{
    unsigned idx = (scan & 0xFFu);
    if (idx == 0 || idx > GIII_BLE_MAX_SCANS) {
        return GIII_ERR_STALE_HANDLE;
    }
    giii_ble_scan_t *s = &b->scans[idx - 1];
    if (!s->used || s->gen != (scan >> 8) || s->owner != owner) {
        return GIII_ERR_STALE_HANDLE;
    }
    s->used = false;
    rescan(b);
    return GIII_OK;
}

static bool matches(const giii_ble_filter_t *f, const giii_ble_adv_report_t *r,
                    const giii_ble_adv_fields_t *a)
{
    if (r->rssi < f->rssi_min) {
        return false;
    }
    if (f->uuid16 != 0) {
        bool hit = false;
        for (uint8_t i = 0; i < a->n16; i++) {
            hit = hit || a->uuid16[i] == f->uuid16;
        }
        if (!hit) {
            return false;
        }
    }
    if (f->has_uuid128) {
        bool hit = false;
        for (uint8_t i = 0; i < a->n128; i++) {
            hit = hit || memcmp(a->uuid128[i], f->uuid128, 16) == 0;
        }
        if (!hit) {
            return false;
        }
    }
    return f->name_prefix[0] == '\0' ||
           strncmp(a->name, f->name_prefix, strlen(f->name_prefix)) == 0;
}

void giii_ble_on_adv(giii_ble_t *b, const giii_ble_adv_report_t *r)
{
    b->reports++;
    giii_ble_adv_fields_t a;
    if (r->len > 31 || giii_ble_adv_parse(r->data, r->len, &a) != GIII_OK) {
        return; /* malformed advertisement: dropped, never handed to apps half-parsed */
    }
    for (int i = 0; i < GIII_BLE_MAX_SCANS; i++) {
        giii_ble_scan_t *s = &b->scans[i];
        if (s->used && matches(&s->f, r, &a)) {
            giii_ble_event_t ev = {.type = GIII_BLE_EV_ADV, .handle = HANDLE(s->gen, i), .adv = r};
            b->reports_delivered++;
            emit(b, s->owner, &ev);
        }
    }
}

/* --- advertising ----------------------------------------------------------------------- */

giii_err_t giii_ble_adv_start(giii_ble_t *b, giii_owner_t owner, const uint8_t *data, uint8_t len,
                              const uint8_t *rsp, uint8_t rsp_len, uint16_t interval_ms,
                              bool connectable, uint16_t *out, char *why, size_t why_len)
{
    if (!allowed(b, owner)) {
        return say(why, why_len, GIII_ERR_DENIED, "Bluetooth permission is not granted");
    }
    giii_ble_adv_fields_t f;
    if (len > 31 || rsp_len > 31 || (len > 0 && giii_ble_adv_parse(data, len, &f) != GIII_OK) ||
        (rsp_len > 0 && giii_ble_adv_parse(rsp, rsp_len, &f) != GIII_OK)) {
        return say(why, why_len, GIII_ERR_INVALID_ARG,
                   "advertising data must be well-formed AD structures of at most 31 bytes");
    }
    if (interval_ms < 20 || interval_ms > 10240) {
        return say(why, why_len, GIII_ERR_INVALID_ARG, "interval must be 20..10240 ms");
    }
    for (int i = 0; i < b->caps.max_adv_sets; i++) {
        giii_ble_advset_t *a = &b->adv[i];
        if (!a->used) {
            giii_err_t err = b->be.adv != NULL ? b->be.adv(b->be.ctx, (uint8_t)i, true, data, len,
                                                           rsp, rsp_len, interval_ms, connectable)
                                               : GIII_OK;
            if (err != GIII_OK) {
                return say(why, why_len, err, "the stack refused to advertise");
            }
            a->gen = NEXT_GEN(a->gen);
            a->used = true;
            a->owner = owner;
            a->connectable = connectable;
            *out = HANDLE(a->gen, i);
            return GIII_OK;
        }
    }
    return say(why, why_len, GIII_ERR_BUSY, "all %u advertising set(s) are in use by other apps",
               b->caps.max_adv_sets);
}

static giii_ble_advset_t *adv_of(giii_ble_t *b, giii_owner_t owner, uint16_t h, int *idx)
{
    unsigned i = (h & 0xFFu);
    if (i == 0 || i > GIII_BLE_MAX_ADV) {
        return NULL;
    }
    giii_ble_advset_t *a = &b->adv[i - 1];
    *idx = (int)i - 1;
    return a->used && a->gen == (h >> 8) && a->owner == owner ? a : NULL;
}

giii_err_t giii_ble_adv_stop(giii_ble_t *b, giii_owner_t owner, uint16_t adv)
{
    int idx;
    giii_ble_advset_t *a = adv_of(b, owner, adv, &idx);
    if (a == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (b->be.adv != NULL) {
        (void)b->be.adv(b->be.ctx, (uint8_t)idx, false, NULL, 0, NULL, 0, 0, false);
    }
    a->used = false;
    return GIII_OK;
}

/* --- connections -------------------------------------------------------------------------- */

static giii_ble_conn_t *conn_of(giii_ble_t *b, uint16_t be_conn)
{
    for (int i = 0; i < GIII_BLE_MAX_CONN; i++) {
        if (b->conns[i].used && b->conns[i].be_conn == be_conn) {
            return &b->conns[i];
        }
    }
    return NULL;
}

static int conn_count(const giii_ble_t *b)
{
    int n = 0;
    for (int i = 0; i < GIII_BLE_MAX_CONN; i++) {
        n += b->conns[i].used ? 1 : 0;
    }
    return n;
}

giii_err_t giii_ble_connect(giii_ble_t *b, giii_owner_t owner, const giii_ble_addr_t *peer,
                            char *why, size_t why_len)
{
    if (!allowed(b, owner)) {
        return say(why, why_len, GIII_ERR_DENIED, "Bluetooth permission is not granted");
    }
    if (!b->caps.central) {
        return say(why, why_len, GIII_ERR_UNSUPPORTED, "the stack has no central role");
    }
    if (conn_count(b) >= b->caps.max_connections) {
        return say(why, why_len, GIII_ERR_BUSY, "all %u connections are in use",
                   b->caps.max_connections);
    }
    for (int i = 0; i < GIII_BLE_MAX_CONN; i++) {
        giii_ble_conn_t *c = &b->conns[i];
        if (!c->used) {
            giii_err_t err = b->be.connect != NULL ? b->be.connect(b->be.ctx, peer) : GIII_OK;
            if (err != GIII_OK) {
                return say(why, why_len, err, "the stack refused to connect");
            }
            memset(c, 0, sizeof(*c));
            c->used = true;
            c->owner = owner;
            c->be_conn = NO_CONN; /* pending */
            c->peer = *peer;
            c->central = true;
            c->mtu = 23;
            return GIII_OK;
        }
    }
    return say(why, why_len, GIII_ERR_BUSY, "no connection slot");
}

void giii_ble_on_connected(giii_ble_t *b, uint16_t be_conn, const giii_ble_addr_t *peer,
                           bool central, uint8_t adv_set)
{
    giii_ble_conn_t *c = NULL;
    if (central) {
        for (int i = 0; i < GIII_BLE_MAX_CONN; i++) {
            giii_ble_conn_t *k = &b->conns[i];
            if (k->used && k->central && k->be_conn == NO_CONN &&
                memcmp(k->peer.addr, peer->addr, 6) == 0) {
                c = k;
                break;
            }
        }
    } else if (adv_set < GIII_BLE_MAX_ADV && b->adv[adv_set].used) {
        for (int i = 0; i < GIII_BLE_MAX_CONN && c == NULL; i++) {
            if (!b->conns[i].used) {
                c = &b->conns[i];
                memset(c, 0, sizeof(*c));
                c->used = true;
                c->owner = b->adv[adv_set].owner; /* the app whose advertisement was answered */
                c->peer = *peer;
                c->mtu = 23;
            }
        }
        if (b->caps.max_adv_sets == 1) {
            b->adv[adv_set].used = false; /* legacy advertising stops on connection */
        }
    }
    if (c == NULL) {
        /* nobody asked for this link (app gone meanwhile, or no slot): drop it */
        if (b->be.disconnect != NULL) {
            (void)b->be.disconnect(b->be.ctx, be_conn);
        }
        return;
    }
    c->be_conn = be_conn;
    giii_ble_event_t ev = {.type = GIII_BLE_EV_CONNECTED, .conn = be_conn, .value = central};
    emit(b, c->owner, &ev);
}

static int slot_index(const giii_ble_t *b, const giii_ble_conn_t *c)
{
    return (int)(c - b->conns);
}

static void forget_conn(giii_ble_t *b, giii_ble_conn_t *c)
{
    int slot = slot_index(b, c);
    for (int s = 0; s < GIII_BLE_MAX_SERVICES; s++) {
        for (int k = 0; k < GIII_GATT_MAX_CHARS; k++) {
            b->svcs[s].sub[k] &= (uint8_t) ~(1u << slot);
        }
    }
    for (int r = 0; r < GIII_BLE_MAX_REQ; r++) {
        if (b->reqs[r].used && b->reqs[r].conn == c->be_conn) {
            giii_ble_event_t ev = {.type = GIII_BLE_EV_GATTC,
                                   .req = b->reqs[r].id,
                                   .conn = c->be_conn,
                                   .err = GIII_ERR_CANCELLED};
            emit(b, b->reqs[r].owner, &ev);
            b->reqs[r].used = false;
        }
    }
    memset(c, 0, sizeof(*c));
}

void giii_ble_on_disconnected(giii_ble_t *b, uint16_t be_conn, giii_err_t reason)
{
    giii_ble_conn_t *c = conn_of(b, be_conn);
    if (c == NULL) {
        return;
    }
    giii_owner_t owner = c->owner;
    forget_conn(b, c);
    giii_ble_event_t ev = {.type = GIII_BLE_EV_DISCONNECTED, .conn = be_conn, .err = reason};
    emit(b, owner, &ev);
    if (b->table_dirty) {
        (void)giii_ble_gatt_apply(b, false);
    }
}

void giii_ble_on_connect_failed(giii_ble_t *b, const giii_ble_addr_t *peer, giii_err_t reason)
{
    if (b == NULL || peer == NULL) {
        return;
    }
    for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
        giii_ble_conn_t *c = &b->conns[i];
        if (c->used && c->central && c->be_conn == NO_CONN &&
            c->peer.addr_type == peer->addr_type && memcmp(c->peer.addr, peer->addr, 6) == 0) {
            giii_owner_t owner = c->owner;
            forget_conn(b, c);
            giii_ble_event_t ev = {
                .type = GIII_BLE_EV_DISCONNECTED, .conn = NO_CONN, .err = reason};
            emit(b, owner, &ev);
            return;
        }
    }
}

giii_err_t giii_ble_disconnect(giii_ble_t *b, giii_owner_t owner, uint16_t conn)
{
    giii_ble_conn_t *c = conn_of(b, conn);
    if (c == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (c->owner != owner) {
        return GIII_ERR_DENIED;
    }
    return b->be.disconnect != NULL ? b->be.disconnect(b->be.ctx, conn) : GIII_OK;
}

bool giii_ble_bonded(const giii_ble_t *b, const giii_ble_addr_t *peer)
{
    for (int i = 0; i < GIII_BLE_MAX_BONDS; i++) {
        if (b->bonds[i].used && memcmp(b->bonds[i].peer.addr, peer->addr, 6) == 0 &&
            b->bonds[i].peer.addr_type == peer->addr_type) {
            return true;
        }
    }
    return false;
}

void giii_ble_on_pair_request(giii_ble_t *b, uint16_t be_conn, uint32_t passkey)
{
    giii_ble_conn_t *c = conn_of(b, be_conn);
    if (c == NULL) {
        if (b->be.pair_reply != NULL) {
            (void)b->be.pair_reply(b->be.ctx, be_conn, false);
        }
        return;
    }
    if (giii_ble_bonded(b, &c->peer)) {
        /* known device reconnecting: no confirmation every time */
        if (b->be.pair_reply != NULL) {
            (void)b->be.pair_reply(b->be.ctx, be_conn, true);
        }
        return;
    }
    if (b->confirm_pairing == NULL) {
        if (b->be.pair_reply != NULL) {
            (void)b->be.pair_reply(b->be.ctx, be_conn, false); /* no UI: never pair silently */
        }
        return;
    }
    c->pairing = true;
    b->confirm_pairing(b->ctx, be_conn, &c->peer, passkey);
}

giii_err_t giii_ble_pair_reply(giii_ble_t *b, uint16_t conn, bool accept)
{
    giii_ble_conn_t *c = conn_of(b, conn);
    if (c == NULL || !c->pairing) {
        return GIII_ERR_STATE;
    }
    c->pairing = false;
    return b->be.pair_reply != NULL ? b->be.pair_reply(b->be.ctx, conn, accept) : GIII_OK;
}

void giii_ble_on_encrypted(giii_ble_t *b, uint16_t be_conn, bool bonded)
{
    giii_ble_conn_t *c = conn_of(b, be_conn);
    if (c == NULL) {
        return;
    }
    c->encrypted = true;
    if (!bonded || giii_ble_bonded(b, &c->peer)) {
        return;
    }
    for (int i = 0; i < GIII_BLE_MAX_BONDS; i++) {
        if (!b->bonds[i].used) {
            b->bonds[i].used = true;
            b->bonds[i].peer = c->peer;
            giii_app_instance_t *a = b->sup != NULL ? giii_sup_app(b->sup, c->owner) : NULL;
            (void)snprintf(b->bonds[i].app, sizeof(b->bonds[i].app), "%s",
                           a != NULL && a->desc != NULL && a->desc->id ? a->desc->id : "");
            return;
        }
    }
}

giii_err_t giii_ble_forget(giii_ble_t *b, const giii_ble_addr_t *peer)
{
    for (int i = 0; i < GIII_BLE_MAX_BONDS; i++) {
        if (b->bonds[i].used && b->bonds[i].peer.addr_type == peer->addr_type &&
            memcmp(b->bonds[i].peer.addr, peer->addr, 6) == 0) {
            giii_err_t err =
                b->be.forget_bond != NULL ? b->be.forget_bond(b->be.ctx, peer) : GIII_OK;
            if (err != GIII_OK) {
                return err;
            }
            memset(&b->bonds[i], 0, sizeof(b->bonds[i]));
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

void giii_ble_on_mtu(giii_ble_t *b, uint16_t be_conn, uint16_t mtu)
{
    giii_ble_conn_t *c = conn_of(b, be_conn);
    if (c != NULL) {
        c->mtu = mtu < 23 ? 23 : (mtu > b->caps.max_mtu ? b->caps.max_mtu : mtu);
    }
}

/* --- GATT server ------------------------------------------------------------------------- */

static bool uuid_eq(const giii_uuid_t *a, const giii_uuid_t *b)
{
    if (a->is16 != b->is16) {
        return false;
    }
    return a->is16 ? a->uuid16 == b->uuid16 : memcmp(a->uuid, b->uuid, sizeof(a->uuid)) == 0;
}

static bool reserved_uuid(const giii_uuid_t *u)
{
    /* GAP / GATT / Device Information / Battery belong to the OS */
    return u->is16 && (u->uuid16 == 0x1800 || u->uuid16 == 0x1801 || u->uuid16 == 0x180A ||
                       u->uuid16 == 0x180F);
}

giii_err_t giii_ble_gatt_add(giii_ble_t *b, giii_owner_t owner, const giii_gatt_svc_def_t *def,
                             uint16_t *out, char *why, size_t why_len)
{
    if (!allowed(b, owner)) {
        return say(why, why_len, GIII_ERR_DENIED, "Bluetooth permission is not granted");
    }
    if (!b->caps.gatt_server) {
        return say(why, why_len, GIII_ERR_UNSUPPORTED, "the stack has no GATT server");
    }
    if (def == NULL || def->nchars == 0 || def->nchars > GIII_GATT_MAX_CHARS) {
        return say(why, why_len, GIII_ERR_INVALID_ARG, "a service needs 1..%d characteristics",
                   GIII_GATT_MAX_CHARS);
    }
    if (reserved_uuid(&def->uuid)) {
        return say(why, why_len, GIII_ERR_DENIED, "service UUID 0x%04X is provided by the OS",
                   def->uuid.uuid16);
    }
    for (uint8_t i = 0; i < def->nchars; i++) {
        const giii_gatt_chr_def_t *c = &def->chars[i];
        uint8_t known = GIII_GATT_READ | GIII_GATT_WRITE | GIII_GATT_WRITE_NR | GIII_GATT_NOTIFY |
                        GIII_GATT_INDICATE | GIII_GATT_ENCRYPTED;
        if ((c->props & (uint8_t)~known) || (c->props & (uint8_t)~GIII_GATT_ENCRYPTED) == 0) {
            return say(why, why_len, GIII_ERR_INVALID_ARG, "characteristic %u: invalid properties",
                       (unsigned)i + 1);
        }
        if (c->max_len == 0 || c->max_len > 512) {
            return say(why, why_len, GIII_ERR_INVALID_ARG, "characteristic %u: length 1..512",
                       (unsigned)i + 1);
        }
        for (uint8_t k = 0; k < i; k++) {
            if (uuid_eq(&def->chars[k].uuid, &c->uuid)) {
                return say(why, why_len, GIII_ERR_INVALID_ARG, "characteristic UUID used twice");
            }
        }
    }
    for (int i = 0; i < GIII_BLE_MAX_SERVICES; i++) {
        giii_ble_svc_t *s = &b->svcs[i];
        if (s->used && uuid_eq(&s->def.uuid, &def->uuid)) {
            return say(why, why_len, GIII_ERR_EXISTS, "another app already serves this UUID");
        }
    }
    for (int i = 0; i < GIII_BLE_MAX_SERVICES; i++) {
        giii_ble_svc_t *s = &b->svcs[i];
        if (!s->used) {
            uint8_t gen = NEXT_GEN(s->gen);
            memset(s, 0, sizeof(*s));
            s->used = true;
            s->gen = gen;
            s->owner = owner;
            s->def = *def;
            s->attr_base = b->next_attr; /* never reused: stale attrs cannot hit a new service */
            b->next_attr = (uint16_t)(b->next_attr + 1 + def->nchars);
            b->table_dirty = true;
            *out = HANDLE(gen, i);
            return GIII_OK;
        }
    }
    return say(why, why_len, GIII_ERR_NO_SPACE, "too many GATT services");
}

static giii_ble_svc_t *svc_of(giii_ble_t *b, giii_owner_t owner, uint16_t h)
{
    unsigned i = (h & 0xFFu);
    if (i == 0 || i > GIII_BLE_MAX_SERVICES) {
        return NULL;
    }
    giii_ble_svc_t *s = &b->svcs[i - 1];
    return s->used && s->gen == (h >> 8) && s->owner == owner ? s : NULL;
}

giii_err_t giii_ble_gatt_remove(giii_ble_t *b, giii_owner_t owner, uint16_t svc)
{
    giii_ble_svc_t *s = svc_of(b, owner, svc);
    if (s == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    s->used = false;
    b->table_dirty = true;
    return GIII_OK;
}

uint16_t giii_ble_attr(const giii_ble_t *b, uint16_t svc, uint8_t chr)
{
    unsigned i = (svc & 0xFFu);
    if (i == 0 || i > GIII_BLE_MAX_SERVICES) {
        return 0;
    }
    const giii_ble_svc_t *s = &b->svcs[i - 1];
    if (!s->used || s->gen != (svc >> 8) || chr >= s->def.nchars) {
        return 0;
    }
    return (uint16_t)(s->attr_base + 1 + chr);
}

giii_err_t giii_ble_gatt_apply(giii_ble_t *b, bool force)
{
    if (!b->table_dirty) {
        return GIII_OK;
    }
    if (!b->caps.dynamic_gatt && conn_count(b) > 0) {
        if (!force) {
            return GIII_ERR_AGAIN;
        }
        for (int i = 0; i < GIII_BLE_MAX_CONN; i++) {
            giii_ble_conn_t *c = &b->conns[i];
            if (c->used) {
                uint16_t be_conn = c->be_conn;
                giii_owner_t owner = c->owner;
                if (b->be.disconnect != NULL && be_conn != NO_CONN) {
                    (void)b->be.disconnect(b->be.ctx, be_conn);
                }
                forget_conn(b, c);
                giii_ble_event_t ev = {
                    .type = GIII_BLE_EV_DISCONNECTED, .conn = be_conn, .err = GIII_ERR_CANCELLED};
                emit(b, owner, &ev);
            }
        }
    }
    if (b->be.gatts_apply != NULL) {
        giii_err_t err = b->be.gatts_apply(b->be.ctx, b);
        if (err != GIII_OK) {
            return err;
        }
    }
    b->table_dirty = false;
    b->table_version++;
    for (int i = 0; i < GIII_BLE_MAX_SERVICES; i++) {
        giii_ble_svc_t *s = &b->svcs[i];
        if (s->used && !s->live) {
            s->live = true;
            giii_ble_event_t ev = {.type = GIII_BLE_EV_SERVICES, .handle = HANDLE(s->gen, i)};
            emit(b, s->owner, &ev);
        }
    }
    return GIII_OK;
}

static giii_ble_svc_t *svc_by_attr(giii_ble_t *b, uint16_t attr, uint8_t *chr)
{
    for (int i = 0; i < GIII_BLE_MAX_SERVICES; i++) {
        giii_ble_svc_t *s = &b->svcs[i];
        if (s->used && s->live && attr > s->attr_base && attr <= s->attr_base + s->def.nchars) {
            *chr = (uint8_t)(attr - s->attr_base - 1);
            return s;
        }
    }
    return NULL;
}

giii_err_t giii_ble_set_value(giii_ble_t *b, giii_owner_t owner, uint16_t svc, uint8_t chr,
                              const uint8_t *data, uint8_t len)
{
    giii_ble_svc_t *s = svc_of(b, owner, svc);
    if (s == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (chr >= s->def.nchars || len > GIII_GATT_VALUE_MAX || len > s->def.chars[chr].max_len) {
        return GIII_ERR_INVALID_ARG;
    }
    memcpy(s->value[chr], data, len);
    s->vlen[chr] = len;
    return GIII_OK;
}

int giii_ble_on_read(giii_ble_t *b, uint16_t be_conn, uint16_t attr, uint8_t *out, uint16_t cap)
{
    uint8_t chr;
    giii_ble_svc_t *s = svc_by_attr(b, attr, &chr);
    giii_ble_conn_t *c = conn_of(b, be_conn);
    if (s == NULL) {
        return -ATT_INVALID_HANDLE;
    }
    const giii_gatt_chr_def_t *d = &s->def.chars[chr];
    if (!(d->props & GIII_GATT_READ)) {
        return -ATT_READ_NOT_PERMITTED;
    }
    if ((d->props & GIII_GATT_ENCRYPTED) && (c == NULL || !c->encrypted)) {
        return -ATT_INSUFFICIENT_ENC;
    }
    uint16_t n = s->vlen[chr] < cap ? s->vlen[chr] : cap;
    memcpy(out, s->value[chr], n);
    return n;
}

uint8_t giii_ble_on_write(giii_ble_t *b, uint16_t be_conn, uint16_t attr, const uint8_t *data,
                          uint16_t len)
{
    uint8_t chr;
    giii_ble_svc_t *s = svc_by_attr(b, attr, &chr);
    giii_ble_conn_t *c = conn_of(b, be_conn);
    if (s == NULL) {
        return ATT_INVALID_HANDLE;
    }
    const giii_gatt_chr_def_t *d = &s->def.chars[chr];
    if (!(d->props & (GIII_GATT_WRITE | GIII_GATT_WRITE_NR))) {
        return ATT_WRITE_NOT_PERMITTED;
    }
    if ((d->props & GIII_GATT_ENCRYPTED) && (c == NULL || !c->encrypted)) {
        return ATT_INSUFFICIENT_ENC;
    }
    if (len > d->max_len) {
        return ATT_INVALID_LENGTH;
    }
    giii_ble_event_t ev = {.type = GIII_BLE_EV_WRITE,
                           .handle = HANDLE(s->gen, s - b->svcs),
                           .conn = be_conn,
                           .chr = chr,
                           .data = data,
                           .len = len};
    emit(b, s->owner, &ev);
    return 0;
}

void giii_ble_on_subscribe(giii_ble_t *b, uint16_t be_conn, uint16_t attr, uint8_t mode)
{
    uint8_t chr;
    giii_ble_svc_t *s = svc_by_attr(b, attr, &chr);
    giii_ble_conn_t *c = conn_of(b, be_conn);
    if (s == NULL || c == NULL) {
        return;
    }
    uint8_t bit = (uint8_t)(1u << slot_index(b, c));
    if (mode != 0) {
        s->sub[chr] |= bit;
    } else {
        s->sub[chr] &= (uint8_t)~bit;
    }
    giii_ble_event_t ev = {.type = GIII_BLE_EV_SUBSCRIBED,
                           .handle = HANDLE(s->gen, s - b->svcs),
                           .conn = be_conn,
                           .chr = chr,
                           .value = mode};
    emit(b, s->owner, &ev);
}

giii_err_t giii_ble_notify(giii_ble_t *b, giii_owner_t owner, uint16_t svc, uint8_t chr,
                           uint16_t conn, const uint8_t *data, uint16_t len)
{
    giii_ble_svc_t *s = svc_of(b, owner, svc);
    if (s == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (chr >= s->def.nchars || !s->live) {
        return GIII_ERR_STATE;
    }
    uint8_t props = s->def.chars[chr].props;
    if (!(props & (GIII_GATT_NOTIFY | GIII_GATT_INDICATE))) {
        return GIII_ERR_DENIED;
    }
    bool indicate = !(props & GIII_GATT_NOTIFY);
    uint16_t attr = (uint16_t)(s->attr_base + 1 + chr);
    int sent = 0;
    for (int i = 0; i < GIII_BLE_MAX_CONN; i++) {
        giii_ble_conn_t *c = &b->conns[i];
        if (!c->used || c->be_conn == NO_CONN || !(s->sub[chr] & (1u << i))) {
            continue;
        }
        if (conn != NO_CONN && c->be_conn != conn) {
            continue;
        }
        if ((props & GIII_GATT_ENCRYPTED) && !c->encrypted) {
            return GIII_ERR_DENIED;
        }
        if (len > c->mtu - 3 || len > s->def.chars[chr].max_len) {
            return GIII_ERR_OVERFLOW; /* larger than one ATT packet for this link */
        }
        if (b->be.notify != NULL) {
            giii_err_t err = b->be.notify(b->be.ctx, c->be_conn, attr, data, len, indicate);
            if (err != GIII_OK) {
                return err;
            }
        }
        sent++;
    }
    return sent > 0 ? GIII_OK : GIII_ERR_NOT_FOUND; /* nobody subscribed */
}

/* --- GATT client ----------------------------------------------------------------------- */

giii_err_t giii_ble_gattc(giii_ble_t *b, giii_owner_t owner, uint8_t op, uint16_t conn,
                          uint16_t attr, const uint8_t *data, uint16_t len, uint16_t *out_req)
{
    giii_ble_conn_t *c = conn_of(b, conn);
    if (c == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (c->owner != owner) {
        return GIII_ERR_DENIED; /* one app cannot drive another app's link */
    }
    if (!b->caps.gatt_client || op < GIII_GATTC_DISCOVER || op > GIII_GATTC_DISCOVER_DESCS) {
        return GIII_ERR_UNSUPPORTED;
    }
    if ((op == GIII_GATTC_WRITE || op == GIII_GATTC_WRITE_NR) && len > c->mtu - 3) {
        return GIII_ERR_OVERFLOW;
    }
    for (int i = 0; i < GIII_BLE_MAX_REQ; i++) {
        giii_ble_req_t *r = &b->reqs[i];
        if (!r->used) {
            uint16_t id = b->next_req++;
            if (b->next_req == 0) {
                b->next_req = 1;
            }
            giii_err_t err = b->be.gattc != NULL
                                 ? b->be.gattc(b->be.ctx, op, conn, attr, data, len, id)
                                 : GIII_ERR_UNSUPPORTED;
            if (err != GIII_OK) {
                return err;
            }
            r->used = true;
            r->id = id;
            r->owner = owner;
            r->conn = conn;
            if (out_req != NULL) {
                *out_req = id;
            }
            return GIII_OK;
        }
    }
    return GIII_ERR_BUSY;
}

void giii_ble_on_gattc_result(giii_ble_t *b, uint16_t req, giii_err_t err, const uint8_t *data,
                              uint16_t len)
{
    for (int i = 0; i < GIII_BLE_MAX_REQ; i++) {
        giii_ble_req_t *r = &b->reqs[i];
        if (r->used && r->id == req) {
            giii_ble_event_t ev = {.type = GIII_BLE_EV_GATTC,
                                   .req = req,
                                   .conn = r->conn,
                                   .err = err,
                                   .data = data,
                                   .len = len};
            giii_owner_t owner = r->owner;
            r->used = false;
            emit(b, owner, &ev);
            return;
        }
    }
    /* late answer for a cancelled request: dropped */
}

void giii_ble_on_notification(giii_ble_t *b, uint16_t be_conn, uint16_t attr, const uint8_t *data,
                              uint16_t len)
{
    giii_ble_conn_t *c = conn_of(b, be_conn);
    if (c != NULL) {
        giii_ble_event_t ev = {
            .type = GIII_BLE_EV_NOTIFIED, .conn = be_conn, .value = attr, .data = data, .len = len};
        emit(b, c->owner, &ev);
    }
}

/* --- lifecycle --------------------------------------------------------------------------- */

void giii_ble_owner_exit(giii_ble_t *b, giii_owner_t owner)
{
    for (int i = 0; i < GIII_BLE_MAX_SCANS; i++) {
        if (b->scans[i].used && b->scans[i].owner == owner) {
            b->scans[i].used = false;
        }
    }
    rescan(b);
    for (int i = 0; i < GIII_BLE_MAX_ADV; i++) {
        if (b->adv[i].used && b->adv[i].owner == owner) {
            if (b->be.adv != NULL) {
                (void)b->be.adv(b->be.ctx, (uint8_t)i, false, NULL, 0, NULL, 0, 0, false);
            }
            b->adv[i].used = false;
        }
    }
    for (int i = 0; i < GIII_BLE_MAX_CONN; i++) {
        giii_ble_conn_t *c = &b->conns[i];
        if (c->used && c->owner == owner) {
            if (b->be.disconnect != NULL && c->be_conn != NO_CONN) {
                (void)b->be.disconnect(b->be.ctx, c->be_conn);
            }
            c->owner = GIII_OWNER_NONE; /* the stack's disconnect event will free it */
            if (c->be_conn == NO_CONN) {
                forget_conn(b, c);
            }
        }
    }
    for (int i = 0; i < GIII_BLE_MAX_SERVICES; i++) {
        if (b->svcs[i].used && b->svcs[i].owner == owner) {
            b->svcs[i].used = false;
            b->table_dirty = true;
        }
    }
    for (int i = 0; i < GIII_BLE_MAX_REQ; i++) {
        if (b->reqs[i].used && b->reqs[i].owner == owner) {
            b->reqs[i].used = false;
        }
    }
    if (b->table_dirty) {
        (void)giii_ble_gatt_apply(b, false);
    }
}
