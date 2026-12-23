#include "giii/net/ble_adapters.h"
#include <string.h>

static bool owns(const giii_ble_t *b, giii_owner_t owner, uint16_t conn)
{
    if (b->sup != NULL && !giii_sup_has_perm(b->sup, owner, GIII_PERM_BLUETOOTH)) {
        return false;
    }
    for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
        if (b->conns[i].used && b->conns[i].be_conn == conn && b->conns[i].owner == owner) {
            return true;
        }
    }
    return false;
}

void giii_ble_hid_poll(giii_ble_hid_t *h)
{
    if (h && h->open && !owns(h->ble, h->owner, h->conn)) {
        giii_ble_hid_close(h);
    }
}

giii_err_t giii_ble_hid_open(giii_ble_hid_t *h, giii_ble_t *ble, giii_owner_t owner,
                             giii_input_router_t *router, uint16_t conn, uint16_t report,
                             uint16_t cccd, uint8_t report_id, const char *name, const uint8_t *map,
                             size_t map_len, char *why, size_t why_len)
{
    if (!h || !ble || !router || !report || !cccd || !map || !name) {
        return GIII_ERR_INVALID_ARG;
    }
    if (!owns(ble, owner, conn)) {
        return GIII_ERR_DENIED;
    }
    memset(h, 0, sizeof(*h));
    giii_err_t err = giii_hid_input_open(&h->input, router, GIII_DEV_BLE_HID, name, 0, 0, map,
                                         map_len, why, why_len);
    if (err != GIII_OK) {
        return err;
    }
    h->ble = ble;
    h->owner = owner;
    h->conn = conn;
    h->report = report;
    h->cccd = cccd;
    h->report_id = report_id;
    err = giii_ble_gattc(ble, owner, GIII_GATTC_SUBSCRIBE, conn, cccd, NULL, 0, &h->request);
    if (err != GIII_OK) {
        giii_hid_input_close(&h->input);
        return err;
    }
    h->open = true;
    return GIII_OK;
}

void giii_ble_hid_close(giii_ble_hid_t *h)
{
    if (!h || !h->open) {
        return;
    }
    if (owns(h->ble, h->owner, h->conn)) {
        (void)giii_ble_gattc(h->ble, h->owner, GIII_GATTC_UNSUBSCRIBE, h->conn, h->cccd, NULL, 0,
                             NULL);
    }
    giii_hid_input_close(&h->input);
    h->open = false;
}

giii_err_t giii_ble_hid_event(giii_ble_hid_t *h, const giii_ble_event_t *ev, int64_t now_us)
{
    if (!h || !ev || !h->open) {
        return GIII_ERR_STATE;
    }
    if (!owns(h->ble, h->owner, h->conn)) {
        giii_ble_hid_close(h);
        return GIII_ERR_CANCELLED;
    }
    if (ev->conn != h->conn) {
        return GIII_ERR_NOT_FOUND;
    }
    if (ev->type == GIII_BLE_EV_DISCONNECTED ||
        (ev->type == GIII_BLE_EV_GATTC && ev->req == h->request && ev->err != GIII_OK)) {
        giii_ble_hid_close(h);
        return ev->err;
    }
    if (ev->type != GIII_BLE_EV_NOTIFIED || ev->value != h->report) {
        return GIII_ERR_NOT_FOUND;
    }
    if ((!ev->data && ev->len) || ev->len > GIII_HID_MAX_REPORT) {
        return GIII_ERR_INVALID_ARG;
    }
    /* HOGP puts the Report ID in the Report Reference descriptor, unlike USB. */
    if (h->input.desc.report_ids) {
        uint8_t packet[GIII_HID_MAX_REPORT + 1];
        packet[0] = h->report_id;
        if (ev->len != 0)
            memcpy(packet + 1, ev->data, ev->len);
        return giii_hid_input_report(&h->input, packet, ev->len + 1u, now_us);
    }
    return giii_hid_input_report(&h->input, ev->data, ev->len, now_us);
}

static void midi_init(giii_ble_midi_t *m, giii_ble_t *ble, giii_owner_t owner,
                      giii_blemidi_cb receive, void *ctx)
{
    memset(m, 0, sizeof(*m));
    m->ble = ble;
    m->owner = owner;
    m->receive = receive;
    m->ctx = ctx;
    for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
        giii_blemidi_dec_init(&m->decoder[i]);
        m->decoder_conn[i] = UINT16_MAX;
    }
}

giii_err_t giii_ble_midi_server(giii_ble_midi_t *m, giii_ble_t *ble, giii_owner_t owner,
                                giii_blemidi_cb receive, void *ctx)
{
    if (!m || !ble || !receive) {
        return GIII_ERR_INVALID_ARG;
    }
    midi_init(m, ble, owner, receive, ctx);
    giii_gatt_svc_def_t def = {.nchars = 1};
    memcpy(def.uuid.uuid, giii_blemidi_service_uuid, 16);
    memcpy(def.chars[0].uuid.uuid, giii_blemidi_char_uuid, 16);
    def.chars[0].props = GIII_GATT_READ | GIII_GATT_WRITE_NR | GIII_GATT_NOTIFY;
    def.chars[0].max_len = GIII_BLEMIDI_MAX_PACKET;
    giii_err_t err = giii_ble_gatt_add(ble, owner, &def, &m->service, NULL, 0);
    if (err != GIII_OK) {
        return err;
    }
    m->server = m->open = true;
    return GIII_OK;
}

giii_err_t giii_ble_midi_client(giii_ble_midi_t *m, giii_ble_t *ble, giii_owner_t owner,
                                uint16_t conn, uint16_t attr, uint16_t cccd,
                                giii_blemidi_cb receive, void *ctx)
{
    if (!m || !ble || !attr || !cccd || !receive) {
        return GIII_ERR_INVALID_ARG;
    }
    if (!owns(ble, owner, conn)) {
        return GIII_ERR_DENIED;
    }
    midi_init(m, ble, owner, receive, ctx);
    m->conn = conn;
    m->attr = attr;
    m->cccd = cccd;
    giii_err_t err =
        giii_ble_gattc(ble, owner, GIII_GATTC_SUBSCRIBE, conn, cccd, NULL, 0, &m->request);
    m->open = err == GIII_OK;
    return err;
}

void giii_ble_midi_close(giii_ble_midi_t *m)
{
    if (!m || !m->open) {
        return;
    }
    if (m->server) {
        (void)giii_ble_gatt_remove(m->ble, m->owner, m->service);
    } else if (owns(m->ble, m->owner, m->conn)) {
        (void)giii_ble_gattc(m->ble, m->owner, GIII_GATTC_UNSUBSCRIBE, m->conn, m->cccd, NULL, 0,
                             NULL);
    }
    m->open = false;
    for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
        giii_blemidi_dec_init(&m->decoder[i]);
        m->decoder_conn[i] = UINT16_MAX;
    }
}

void giii_ble_midi_poll(giii_ble_midi_t *m)
{
    if (!m || !m->open) {
        return;
    }
    bool live =
        m->server ? giii_ble_attr(m->ble, m->service, 0) != 0 : owns(m->ble, m->owner, m->conn);
    if (!live || (m->ble->sup && !giii_sup_has_perm(m->ble->sup, m->owner, GIII_PERM_BLUETOOTH))) {
        giii_ble_midi_close(m);
    }
}

giii_err_t giii_ble_midi_event(giii_ble_midi_t *m, const giii_ble_event_t *ev)
{
    if (!m || !ev || !m->open) {
        return GIII_ERR_STATE;
    }
    if (!m->server && ev->conn != m->conn) {
        return GIII_ERR_NOT_FOUND;
    }
    if (ev->type == GIII_BLE_EV_DISCONNECTED) {
        for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
            if (m->decoder_conn[i] == ev->conn) {
                giii_blemidi_dec_init(&m->decoder[i]);
                m->decoder_conn[i] = UINT16_MAX;
            }
        }
        if (!m->server) {
            giii_ble_midi_close(m);
        }
        return GIII_OK;
    }
    if (!m->server && !owns(m->ble, m->owner, m->conn)) {
        giii_ble_midi_close(m);
        return GIII_ERR_CANCELLED;
    }
    if (!m->server && ev->type == GIII_BLE_EV_GATTC && ev->req == m->request &&
        ev->err != GIII_OK) {
        giii_ble_midi_close(m);
        return ev->err;
    }
    bool packet = m->server
                      ? ev->type == GIII_BLE_EV_WRITE && ev->handle == m->service && ev->chr == 0
                      : ev->type == GIII_BLE_EV_NOTIFIED && ev->value == m->attr;
    if (!packet) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_ble_midi_poll(m);
    if (!m->open || !owns(m->ble, m->owner, ev->conn)) {
        return GIII_ERR_DENIED;
    }
    for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
        if (m->decoder_conn[i] == ev->conn) {
            return giii_blemidi_decode(&m->decoder[i], ev->data, ev->len, m->receive, m->ctx);
        }
    }
    for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
        if (m->decoder_conn[i] == UINT16_MAX) {
            m->decoder_conn[i] = ev->conn;
            return giii_blemidi_decode(&m->decoder[i], ev->data, ev->len, m->receive, m->ctx);
        }
    }
    return GIII_ERR_BUSY;
}

giii_err_t giii_ble_midi_send(giii_ble_midi_t *m, uint16_t conn, uint16_t timestamp_ms,
                              const uint8_t *msg, size_t len)
{
    if (!m || !m->open || !owns(m->ble, m->owner, conn) || (!m->server && conn != m->conn)) {
        return GIII_ERR_DENIED;
    }
    uint16_t mtu = 23;
    for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
        if (m->ble->conns[i].used && m->ble->conns[i].be_conn == conn) {
            mtu = m->ble->conns[i].mtu;
        }
    }
    giii_blemidi_enc_t encoder;
    giii_blemidi_enc_init(&encoder, mtu);
    giii_err_t err = giii_blemidi_add(&encoder, timestamp_ms, msg, len);
    if (err != GIII_OK) {
        return err;
    }
    return m->server
               ? giii_ble_notify(m->ble, m->owner, m->service, 0, conn, encoder.buf, encoder.len)
               : giii_ble_gattc(m->ble, m->owner, GIII_GATTC_WRITE_NR, conn, m->attr, encoder.buf,
                                encoder.len, NULL);
}
