/* ESP-IDF 5.5 NimBLE provider. Stack callbacks never call an app or mutate the
 * broker: bounded events are applied by the OS poll. ATT reads use snapshots. */
#include "giii/net/esp.h"

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include <stdatomic.h>
#include <string.h>

#define PAYLOAD 512
#define EVENT_COUNT 24
#define CHAR_COUNT (GIII_BLE_MAX_SERVICES * GIII_GATT_MAX_CHARS)

enum {
    EV_ADV = 1,
    EV_CONNECT,
    EV_FAIL,
    EV_DISCONNECT,
    EV_PAIR,
    EV_ENCRYPT,
    EV_MTU,
    EV_WRITE,
    EV_SUBSCRIBE,
    EV_RESULT,
    EV_NOTIFY,
    EV_RESET
};
typedef struct {
    uint8_t type, mode;
    uint16_t conn, attr, req, len;
    uint32_t value;
    giii_err_t err;
    giii_ble_addr_t peer;
    giii_ble_adv_report_t adv;
    uint8_t data[PAYLOAD];
} event_t;
typedef struct {
    uint16_t logical, actual, max_len;
    uint8_t props, len;
    bool live;
    uint8_t value[GIII_GATT_VALUE_MAX];
} mapping_t;
typedef struct {
    bool used;
    uint16_t req, conn, len;
    uint8_t data[PAYLOAD];
} request_t;
typedef struct {
    uint16_t conn;
    uint8_t action;
    uint32_t passkey;
} pairing_t;
typedef struct {
    QueueHandle_t events;
    StaticQueue_t queue_control;
    uint8_t *queue_storage;
    SemaphoreHandle_t mutex;
    atomic_bool ready, overflow;
    uint8_t addr_type;
    bool started, bonds_loaded;
    giii_ble_addr_t connecting;
    bool scan, active;
    atomic_bool adv;
    uint8_t adv_data[31], rsp[31], adv_len, rsp_len;
    uint16_t interval;
    bool connectable;
    struct ble_gatt_svc_def services[GIII_BLE_MAX_SERVICES + 1];
    struct ble_gatt_chr_def chars[GIII_BLE_MAX_SERVICES][GIII_GATT_MAX_CHARS + 1];
    ble_uuid_any_t svc_uuid[GIII_BLE_MAX_SERVICES];
    ble_uuid_any_t chr_uuid[GIII_BLE_MAX_SERVICES][GIII_GATT_MAX_CHARS];
    mapping_t map[CHAR_COUNT];
    request_t requests[GIII_BLE_MAX_REQ];
    pairing_t pairing[GIII_BLE_MAX_CONN];
} state_t;
/* Callbacks are normal tasks, never ISR/IRAM: tables and packet buffers can
 * live in PSRAM. Only this pointer is static DIRAM. No budget increase guessed. */
static state_t *state;
#define s (*state)

void ble_store_config_init(void);
static int gap_event(struct ble_gap_event *ev, void *ctx);

static giii_err_t result(int rc)
{
    switch (rc) {
    case 0:
        return GIII_OK;
    case BLE_HS_EBUSY:
        return GIII_ERR_BUSY;
    case BLE_HS_EALREADY:
        return GIII_ERR_STATE;
    case BLE_HS_ENOMEM:
        return GIII_ERR_NO_MEM;
    case BLE_HS_ENOTCONN:
        return GIII_ERR_UNAVAILABLE;
    case BLE_HS_ETIMEOUT:
        return GIII_ERR_TIMEOUT;
    case BLE_HS_EINVAL:
        return GIII_ERR_INVALID_ARG;
    default:
        return GIII_ERR_IO;
    }
}
static bool enqueue(const event_t *e)
{
    if (xQueueSend(s.events, e, 0) == pdTRUE) {
        return true;
    }
    atomic_store(&s.overflow, true);
    return false;
}
static giii_ble_addr_t address(const ble_addr_t *a)
{
    giii_ble_addr_t out = {.addr_type = a->type};
    memcpy(out.addr, a->val, 6);
    return out;
}
static mapping_t *find_actual(uint16_t actual)
{
    for (unsigned i = 0; i < CHAR_COUNT; i++) {
        if (s.map[i].logical && s.map[i].actual == actual) {
            return &s.map[i];
        }
    }
    return NULL;
}
static uint16_t actual_handle(uint16_t logical)
{
    for (unsigned i = 0; i < CHAR_COUNT; i++) {
        if (s.map[i].logical == logical) {
            return s.map[i].actual;
        }
    }
    return 0;
}

static int access_value(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)attr;
    mapping_t *m = arg;
    int rc = 0;
    xSemaphoreTake(s.mutex, portMAX_DELAY);
    if (!m->live) {
        rc = BLE_ATT_ERR_INVALID_HANDLE;
    } else if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        rc = os_mbuf_append(ctxt->om, m->value, m->len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    } else if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        event_t e = {.type = EV_WRITE, .conn = conn, .attr = m->logical};
        e.len = OS_MBUF_PKTLEN(ctxt->om);
        if (e.len > m->max_len || e.len > sizeof(e.data)) {
            rc = BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        } else if (os_mbuf_copydata(ctxt->om, 0, e.len, e.data) != 0 || !enqueue(&e)) {
            rc = BLE_ATT_ERR_INSUFFICIENT_RES;
        }
    } else {
        rc = BLE_ATT_ERR_UNLIKELY;
    }
    xSemaphoreGive(s.mutex);
    return rc;
}

static int gap_event(struct ble_gap_event *ev, void *ctx)
{
    (void)ctx;
    event_t e = {0};
    struct ble_gap_conn_desc d;
    switch (ev->type) {
    case BLE_GAP_EVENT_DISC:
        e.type = EV_ADV;
        e.adv.peer = address(&ev->disc.addr);
        e.adv.rssi = ev->disc.rssi;
        e.adv.scan_rsp = ev->disc.event_type == BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP;
        e.adv.connectable = ev->disc.event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND ||
                            ev->disc.event_type == BLE_HCI_ADV_RPT_EVTYPE_DIR_IND;
        e.adv.len = ev->disc.length_data > 31 ? 31 : ev->disc.length_data;
        memcpy(e.adv.data, ev->disc.data, e.adv.len);
        break;
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status) {
            e.type = EV_FAIL;
            xSemaphoreTake(s.mutex, portMAX_DELAY);
            e.peer = s.connecting;
            xSemaphoreGive(s.mutex);
            e.err = result(ev->connect.status);
        } else if (ble_gap_conn_find(ev->connect.conn_handle, &d) == 0) {
            e.type = EV_CONNECT;
            e.conn = d.conn_handle;
            e.mode = d.role == BLE_GAP_ROLE_MASTER;
            e.peer = address(e.mode ? &d.peer_ota_addr : &d.peer_id_addr);
            if (!e.mode) {
                xSemaphoreTake(s.mutex, portMAX_DELAY);
                s.adv = false;
                xSemaphoreGive(s.mutex);
            }
            (void)ble_gattc_exchange_mtu(d.conn_handle, NULL, NULL);
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        e.type = EV_DISCONNECT;
        e.conn = ev->disconnect.conn.conn_handle;
        e.err = GIII_ERR_UNAVAILABLE;
        xSemaphoreTake(s.mutex, portMAX_DELAY);
        for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
            if (s.pairing[i].conn == e.conn)
                s.pairing[i].conn = UINT16_MAX;
        }
        xSemaphoreGive(s.mutex);
        break;
    case BLE_GAP_EVENT_MTU:
        e.type = EV_MTU;
        e.conn = ev->mtu.conn_handle;
        e.value = ev->mtu.value;
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        if (!ev->enc_change.status && ble_gap_conn_find(ev->enc_change.conn_handle, &d) == 0) {
            e.type = EV_ENCRYPT;
            e.conn = d.conn_handle;
            e.mode = d.sec_state.bonded;
            e.value = d.sec_state.encrypted;
            e.peer = address(&d.peer_id_addr);
        }
        break;
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        uint8_t action = ev->passkey.params.action;
        /* Input/OOB require data absent from the broker's yes/no contract. */
        if (action != BLE_SM_IOACT_NUMCMP && action != BLE_SM_IOACT_DISP) {
            (void)ble_gap_terminate(ev->passkey.conn_handle, BLE_ERR_AUTH_FAIL);
            return 0;
        }
        e.type = EV_PAIR;
        e.conn = ev->passkey.conn_handle;
        e.value =
            action == BLE_SM_IOACT_NUMCMP ? ev->passkey.params.numcmp : esp_random() % 1000000;
        bool stored = false;
        xSemaphoreTake(s.mutex, portMAX_DELAY);
        for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
            if (s.pairing[i].conn == UINT16_MAX || s.pairing[i].conn == e.conn) {
                s.pairing[i] = (pairing_t){.conn = e.conn, .action = action, .passkey = e.value};
                stored = true;
                break;
            }
        }
        xSemaphoreGive(s.mutex);
        if (!stored) {
            (void)ble_gap_terminate(e.conn, BLE_ERR_AUTH_FAIL);
            return 0;
        }
        break;
    }
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        /* Never discard an existing bond automatically to accommodate a peer. */
        return BLE_GAP_REPEAT_PAIRING_IGNORE;
    case BLE_GAP_EVENT_SUBSCRIBE:
        e.type = EV_SUBSCRIBE;
        e.conn = ev->subscribe.conn_handle;
        e.mode = ev->subscribe.cur_indicate ? 2 : ev->subscribe.cur_notify ? 1 : 0;
        xSemaphoreTake(s.mutex, portMAX_DELAY);
        mapping_t *m = find_actual(ev->subscribe.attr_handle);
        e.attr = m ? m->logical : 0;
        xSemaphoreGive(s.mutex);
        break;
    case BLE_GAP_EVENT_NOTIFY_RX:
        e.type = EV_NOTIFY;
        e.conn = ev->notify_rx.conn_handle;
        e.attr = ev->notify_rx.attr_handle;
        e.len = OS_MBUF_PKTLEN(ev->notify_rx.om);
        if (e.len > sizeof(e.data) || os_mbuf_copydata(ev->notify_rx.om, 0, e.len, e.data) != 0) {
            atomic_store(&s.overflow, true);
            return 0;
        }
        break;
    default:
        return 0;
    }
    if (e.type) {
        if (!enqueue(&e) && e.type == EV_CONNECT) {
            /* Queue loss must not strand a link unknown to the broker. */
            (void)ble_gap_terminate(e.conn, BLE_ERR_REM_USER_CONN_TERM);
        }
    }
    return 0;
}

static giii_err_t scan(void *ctx, bool on, bool active)
{
    (void)ctx;
    if (!atomic_load(&s.ready)) {
        return GIII_ERR_AGAIN;
    }
    int rc;
    if (!on) {
        rc = ble_gap_disc_active() ? ble_gap_disc_cancel() : 0;
    } else {
        struct ble_gap_disc_params p = {.passive = !active, .filter_duplicates = 0};
        rc = ble_gap_disc(s.addr_type, BLE_HS_FOREVER, &p, gap_event, NULL);
    }
    if (!rc) {
        s.scan = on;
        s.active = active;
    }
    return result(rc);
}
static giii_err_t advertise(void *ctx, uint8_t set, bool on, const uint8_t *data, uint8_t len,
                            const uint8_t *rsp, uint8_t rsp_len, uint16_t interval,
                            bool connectable)
{
    (void)ctx;
    if (set != 0) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (!atomic_load(&s.ready)) {
        return GIII_ERR_AGAIN;
    }
    if (!on) {
        int rc = ble_gap_adv_active() ? ble_gap_adv_stop() : 0;
        if (!rc) {
            s.adv = false;
        }
        return result(rc);
    }
    int rc = ble_gap_adv_set_data(data, len);
    if (!rc) {
        rc = ble_gap_adv_rsp_set_data(rsp, rsp_len);
    }
    struct ble_gap_adv_params p = {.conn_mode =
                                       connectable ? BLE_GAP_CONN_MODE_UND : BLE_GAP_CONN_MODE_NON,
                                   .disc_mode = BLE_GAP_DISC_MODE_GEN};
    uint32_t units = (uint32_t)interval * 8 / 5;
    if (units < 0x20) {
        units = 0x20;
    }
    if (units > 0x4000) {
        units = 0x4000;
    }
    p.itvl_min = p.itvl_max = (uint16_t)units;
    if (!rc) {
        rc = ble_gap_adv_start(s.addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    }
    if (!rc) {
        memcpy(s.adv_data, data, len);
        memcpy(s.rsp, rsp, rsp_len);
        s.adv_len = len;
        s.rsp_len = rsp_len;
        s.interval = interval;
        s.connectable = connectable;
        s.adv = true;
    }
    return result(rc);
}
static giii_err_t connect_peer(void *ctx, const giii_ble_addr_t *peer)
{
    (void)ctx;
    if (!atomic_load(&s.ready)) {
        return GIII_ERR_AGAIN;
    }
    if (ble_gap_conn_active())
        return GIII_ERR_BUSY;
    if (ble_gap_disc_active()) {
        int rc = ble_gap_disc_cancel();
        if (rc != 0)
            return result(rc);
    }
    ble_addr_t a = {.type = peer->addr_type};
    memcpy(a.val, peer->addr, 6);
    xSemaphoreTake(s.mutex, portMAX_DELAY);
    s.connecting = *peer;
    xSemaphoreGive(s.mutex);
    return result(ble_gap_connect(s.addr_type, &a, 15000, NULL, gap_event, NULL));
}
static giii_err_t disconnect_peer(void *ctx, uint16_t conn)
{
    (void)ctx;
    return result(ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM));
}
static giii_err_t pair_reply(void *ctx, uint16_t conn, bool accept)
{
    (void)ctx;
    struct ble_sm_io io = {0};
    bool found = false;
    xSemaphoreTake(s.mutex, portMAX_DELAY);
    for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
        if (s.pairing[i].conn == conn) {
            io.action = s.pairing[i].action;
            io.passkey = s.pairing[i].passkey;
            s.pairing[i].conn = UINT16_MAX;
            found = true;
            break;
        }
    }
    xSemaphoreGive(s.mutex);
    if (!found) {
        return GIII_ERR_STATE;
    }
    if (!accept && io.action != BLE_SM_IOACT_NUMCMP) {
        return disconnect_peer(NULL, conn);
    }
    if (io.action == BLE_SM_IOACT_NUMCMP) {
        io.numcmp_accept = accept;
    }
    return result(ble_sm_inject_io(conn, &io));
}
static void uuid_set(ble_uuid_any_t *out, const giii_uuid_t *in)
{
    memset(out, 0, sizeof(*out));
    if (in->is16) {
        out->u16.u.type = BLE_UUID_TYPE_16;
        out->u16.value = in->uuid16;
    } else {
        out->u128.u.type = BLE_UUID_TYPE_128;
        memcpy(out->u128.value, in->uuid, 16);
    }
}
static giii_err_t apply(void *ctx, const giii_ble_t *b)
{
    (void)ctx;
    if (!atomic_load(&s.ready)) {
        return GIII_ERR_AGAIN;
    }
    /* NimBLE reset refuses live links, advertising and discovery procedures. */
    bool was_scan = s.scan, was_adv = s.adv;
    if (ble_gap_conn_active()) {
        return GIII_ERR_AGAIN;
    }
    if (was_adv) {
        (void)ble_gap_adv_stop();
    }
    if (was_scan) {
        (void)ble_gap_disc_cancel();
    }
    int rc = ble_gatts_reset();
    if (rc) {
        goto resume;
    }
    xSemaphoreTake(s.mutex, portMAX_DELAY);
    memset(s.services, 0, sizeof(s.services));
    memset(s.chars, 0, sizeof(s.chars));
    memset(s.map, 0, sizeof(s.map));
    unsigned ns = 0, nm = 0;
    for (unsigned i = 0; i < GIII_BLE_MAX_SERVICES; i++) {
        const giii_ble_svc_t *svc = &b->svcs[i];
        if (!svc->used) {
            continue;
        }
        uuid_set(&s.svc_uuid[ns], &svc->def.uuid);
        s.services[ns] = (struct ble_gatt_svc_def){.type = BLE_GATT_SVC_TYPE_PRIMARY,
                                                   .uuid = &s.svc_uuid[ns].u,
                                                   .characteristics = s.chars[ns]};
        for (unsigned k = 0; k < svc->def.nchars; k++, nm++) {
            const giii_gatt_chr_def_t *def = &svc->def.chars[k];
            mapping_t *m = &s.map[nm];
            m->logical = svc->attr_base + 1 + k;
            m->max_len = def->max_len;
            m->props = def->props;
            m->live = true;
            m->len = svc->vlen[k];
            memcpy(m->value, svc->value[k], m->len);
            uuid_set(&s.chr_uuid[ns][k], &def->uuid);
            uint16_t flags = 0;
            if (def->props & GIII_GATT_READ)
                flags |= BLE_GATT_CHR_F_READ;
            if (def->props & GIII_GATT_WRITE)
                flags |= BLE_GATT_CHR_F_WRITE;
            if (def->props & GIII_GATT_WRITE_NR)
                flags |= BLE_GATT_CHR_F_WRITE_NO_RSP;
            if (def->props & GIII_GATT_NOTIFY)
                flags |= BLE_GATT_CHR_F_NOTIFY;
            if (def->props & GIII_GATT_INDICATE)
                flags |= BLE_GATT_CHR_F_INDICATE;
            if (def->props & GIII_GATT_ENCRYPTED) {
                if (def->props & GIII_GATT_READ)
                    flags |= BLE_GATT_CHR_F_READ_ENC;
                if (def->props & (GIII_GATT_WRITE | GIII_GATT_WRITE_NR))
                    flags |= BLE_GATT_CHR_F_WRITE_ENC;
            }
            s.chars[ns][k] = (struct ble_gatt_chr_def){.uuid = &s.chr_uuid[ns][k].u,
                                                       .access_cb = access_value,
                                                       .arg = m,
                                                       .flags = flags,
                                                       .val_handle = &m->actual};
        }
        ns++;
    }
    xSemaphoreGive(s.mutex);
    ble_svc_gap_init();
    ble_svc_gatt_init();
    rc = ble_gatts_count_cfg(s.services);
    if (!rc)
        rc = ble_gatts_add_svcs(s.services);
    if (!rc)
        rc = ble_gatts_start();
resume:
    if (was_scan) {
        s.scan = false;
        (void)scan(NULL, true, s.active);
    }
    if (was_adv) {
        s.adv = false;
        (void)advertise(NULL, 0, true, s.adv_data, s.adv_len, s.rsp, s.rsp_len, s.interval,
                        s.connectable);
    }
    return rc == BLE_HS_EBUSY ? GIII_ERR_AGAIN : result(rc);
}
static giii_err_t notify(void *ctx, uint16_t conn, uint16_t attr, const uint8_t *data, uint16_t len,
                         bool indicate)
{
    (void)ctx;
    uint16_t actual = actual_handle(attr);
    if (!actual) {
        return GIII_ERR_STALE_HANDLE;
    }
    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
    if (!om) {
        return GIII_ERR_NO_MEM;
    }
    return result(indicate ? ble_gatts_indicate_custom(conn, actual, om)
                           : ble_gatts_notify_custom(conn, actual, om));
}

static void finish_request(request_t *r, int status)
{
    event_t e = {.type = EV_RESULT,
                 .conn = r->conn,
                 .req = r->req,
                 .err = status == BLE_HS_EDONE ? GIII_OK : result(status),
                 .len = r->len};
    memcpy(e.data, r->data, r->len);
    (void)enqueue(&e);
    xSemaphoreTake(s.mutex, portMAX_DELAY);
    r->used = false;
    xSemaphoreGive(s.mutex);
}
static int read_result(uint16_t conn, const struct ble_gatt_error *error,
                       struct ble_gatt_attr *attr, void *arg)
{
    (void)conn;
    request_t *r = arg;
    if (!error->status && attr) {
        uint16_t len = OS_MBUF_PKTLEN(attr->om);
        if ((unsigned)r->len + len > sizeof(r->data) ||
            os_mbuf_copydata(attr->om, 0, len, r->data + r->len) != 0) {
            finish_request(r, BLE_HS_ENOMEM);
            return BLE_HS_ENOMEM;
        }
        r->len += len;
    }
    finish_request(r, error->status);
    return 0;
}
static int write_result(uint16_t conn, const struct ble_gatt_error *error,
                        struct ble_gatt_attr *attr, void *arg)
{
    (void)conn;
    (void)attr;
    finish_request(arg, error->status);
    return 0;
}
static int discovery_record(request_t *r, uint8_t tag, uint16_t a, uint16_t b, uint8_t props,
                            const ble_uuid_t *uuid)
{
    uint8_t n = uuid->type == BLE_UUID_TYPE_16 ? 2 : 16;
    if ((unsigned)r->len + 7 + n > sizeof(r->data)) {
        finish_request(r, BLE_HS_ENOMEM);
        return BLE_HS_ENOMEM;
    }
    uint8_t *p = r->data + r->len;
    p[0] = tag;
    p[1] = a;
    p[2] = a >> 8;
    p[3] = b;
    p[4] = b >> 8;
    p[5] = props;
    p[6] = n;
    if (n == 2) {
        uint16_t value = BLE_UUID16(uuid)->value;
        p[7] = value;
        p[8] = value >> 8;
    } else if (uuid->type == BLE_UUID_TYPE_128) {
        memcpy(p + 7, BLE_UUID128(uuid)->value, 16);
    } else {
        /* NimBLE's 32-bit UUIDs expand to the Bluetooth base UUID. */
        const uint8_t base[16] = {0xfb, 0x34, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80,
                                  0x00, 0x10, 0x00, 0x00, 0,    0,    0,    0};
        memcpy(p + 7, base, 16);
        uint32_t value = BLE_UUID32(uuid)->value;
        for (unsigned i = 0; i < 4; i++)
            p[19 + i] = value >> (8 * i);
    }
    r->len += 7 + n;
    return 0;
}
static int service_result(uint16_t conn, const struct ble_gatt_error *error,
                          const struct ble_gatt_svc *svc, void *arg)
{
    (void)conn;
    if (error->status) {
        finish_request(arg, error->status);
        return 0;
    }
    return discovery_record(arg, 1, svc->start_handle, svc->end_handle, 0, &svc->uuid.u);
}
static int char_result(uint16_t conn, const struct ble_gatt_error *error,
                       const struct ble_gatt_chr *chr, void *arg)
{
    (void)conn;
    if (error->status) {
        finish_request(arg, error->status);
        return 0;
    }
    return discovery_record(arg, 2, chr->def_handle, chr->val_handle, chr->properties,
                            &chr->uuid.u);
}
static int descriptor_result(uint16_t conn, const struct ble_gatt_error *error, uint16_t chr_handle,
                             const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)conn;
    if (error->status) {
        finish_request(arg, error->status);
        return 0;
    }
    return discovery_record(arg, 3, dsc->handle, chr_handle, 0, &dsc->uuid.u);
}
static giii_err_t gatt_client(void *ctx, uint8_t op, uint16_t conn, uint16_t attr,
                              const uint8_t *data, uint16_t len, uint16_t req)
{
    (void)ctx;
    request_t *r = NULL;
    xSemaphoreTake(s.mutex, portMAX_DELAY);
    for (unsigned i = 0; i < GIII_BLE_MAX_REQ; i++) {
        if (!s.requests[i].used) {
            r = &s.requests[i];
            memset(r, 0, sizeof(*r));
            r->used = true;
            r->conn = conn;
            r->req = req;
            break;
        }
    }
    xSemaphoreGive(s.mutex);
    if (!r)
        return GIII_ERR_BUSY;
    int rc;
    switch (op) {
    case GIII_GATTC_DISCOVER:
        rc = ble_gattc_disc_all_svcs(conn, service_result, r);
        break;
    case GIII_GATTC_DISCOVER_CHARS:
        rc = ble_gattc_disc_all_chrs(conn, attr ? attr : 1, UINT16_MAX, char_result, r);
        break;
    case GIII_GATTC_DISCOVER_DESCS:
        rc = ble_gattc_disc_all_dscs(conn, attr ? attr : 1, UINT16_MAX, descriptor_result, r);
        break;
    case GIII_GATTC_READ:
        rc = ble_gattc_read(conn, attr, read_result, r);
        break;
    case GIII_GATTC_WRITE:
        rc = ble_gattc_write_flat(conn, attr, data, len, write_result, r);
        break;
    case GIII_GATTC_WRITE_NR:
        rc = ble_gattc_write_no_rsp_flat(conn, attr, data, len);
        if (!rc)
            finish_request(r, 0);
        break;
    case GIII_GATTC_SUBSCRIBE:
    case GIII_GATTC_UNSUBSCRIBE: {
        uint8_t cccd[2] = {op == GIII_GATTC_SUBSCRIBE ? 1 : 0, 0};
        if (len) {
            if (len != 2 || !data || data[1] || (data[0] != 1 && data[0] != 2) ||
                op != GIII_GATTC_SUBSCRIBE) {
                rc = BLE_HS_EINVAL;
                break;
            }
            memcpy(cccd, data, 2);
        }
        rc = ble_gattc_write_flat(conn, attr, cccd, 2, write_result, r);
        break;
    }
    default:
        rc = BLE_HS_EINVAL;
        break;
    }
    if (rc)
        r->used = false;
    return result(rc);
}
static giii_err_t forget(void *ctx, const giii_ble_addr_t *peer)
{
    (void)ctx;
    ble_addr_t a = {.type = peer->addr_type};
    memcpy(a.val, peer->addr, 6);
    return result(ble_store_util_delete_peer(&a));
}
static void on_sync(void)
{
    if (ble_hs_util_ensure_addr(0) == 0 && ble_hs_id_infer_auto(0, &s.addr_type) == 0) {
        atomic_store(&s.ready, true);
    }
}
static void on_reset(int reason)
{
    (void)reason;
    atomic_store(&s.ready, false);
    event_t e = {.type = EV_RESET};
    (void)enqueue(&e);
}
static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static int store_status(struct ble_store_status_event *event, void *arg)
{
    (void)event;
    (void)arg;
    /* A full bond store needs an explicit OS forget, never automatic eviction. */
    return BLE_HS_ENOMEM;
}

giii_err_t giii_ble_esp_backend(giii_ble_backend_t *out, giii_ble_caps_t *caps)
{
    if (!out || !caps)
        return GIII_ERR_INVALID_ARG;
    if (state != NULL && s.started)
        return GIII_ERR_BUSY;
    /* Never erase NVS on error: it contains bonds and other OS-owned settings. */
    if (nvs_flash_init() != ESP_OK)
        return GIII_ERR_UNAVAILABLE;
    state = heap_caps_calloc_prefer(1, sizeof(*state), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (state == NULL)
        return GIII_ERR_NO_MEM;
    s.queue_storage = heap_caps_malloc_prefer(EVENT_COUNT * sizeof(event_t), 2, MALLOC_CAP_SPIRAM,
                                              MALLOC_CAP_INTERNAL);
    s.events = s.queue_storage ? xQueueCreateStatic(EVENT_COUNT, sizeof(event_t), s.queue_storage,
                                                    &s.queue_control)
                               : NULL;
    s.mutex = xSemaphoreCreateMutex();
    if (!s.events || !s.mutex) {
        if (s.events)
            vQueueDelete(s.events);
        if (s.mutex)
            vSemaphoreDelete(s.mutex);
        heap_caps_free(s.queue_storage);
        heap_caps_free(state);
        state = NULL;
        return GIII_ERR_NO_MEM;
    }
    if (nimble_port_init() != ESP_OK) {
        vQueueDelete(s.events);
        vSemaphoreDelete(s.mutex);
        heap_caps_free(s.queue_storage);
        heap_caps_free(state);
        state = NULL;
        return GIII_ERR_UNAVAILABLE;
    }
    for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++)
        s.pairing[i].conn = UINT16_MAX;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.store_status_cb = store_status;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_YESNO;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    (void)ble_svc_gap_device_name_set("GiiiCon");
    (void)ble_att_set_preferred_mtu(247);
    ble_store_config_init();
    s.started = true;
    *out = (giii_ble_backend_t){.scan = scan,
                                .adv = advertise,
                                .connect = connect_peer,
                                .disconnect = disconnect_peer,
                                .pair_reply = pair_reply,
                                .gatts_apply = apply,
                                .notify = notify,
                                .gattc = gatt_client,
                                .forget_bond = forget};
    *caps = (giii_ble_caps_t){.le = true,
                              .central = true,
                              .peripheral = true,
                              .gatt_client = true,
                              .gatt_server = true,
                              .dynamic_gatt = false,
                              .max_connections = CONFIG_BT_NIMBLE_MAX_CONNECTIONS,
                              .max_adv_sets = 1,
                              .max_mtu = 247,
                              .stack = "nimble"};
    nimble_port_freertos_init(host_task);
    return GIII_OK;
}

void giii_ble_esp_poll(giii_ble_t *b)
{
    if (!state || !s.started || !b)
        return;
    if (atomic_load(&s.ready) && !s.bonds_loaded) {
        ble_addr_t peers[GIII_BLE_MAX_BONDS];
        int count = 0;
        if (ble_store_util_bonded_peers(peers, &count, GIII_BLE_MAX_BONDS) == 0) {
            for (int i = 0; i < count; i++) {
                b->bonds[i].used = true;
                b->bonds[i].peer = address(&peers[i]);
            }
            s.bonds_loaded = true;
        }
    }
    event_t e;
    while (xQueueReceive(s.events, &e, 0) == pdTRUE) {
        switch (e.type) {
        case EV_ADV:
            giii_ble_on_adv(b, &e.adv);
            break;
        case EV_CONNECT:
            giii_ble_on_connected(b, e.conn, &e.peer, e.mode, 0);
            break;
        case EV_FAIL:
            giii_ble_on_connect_failed(b, &e.peer, e.err);
            break;
        case EV_DISCONNECT:
            giii_ble_on_disconnected(b, e.conn, e.err);
            break;
        case EV_PAIR:
            giii_ble_on_pair_request(b, e.conn, e.value);
            break;
        case EV_ENCRYPT:
            if (e.value) {
                for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
                    if (b->conns[i].used && b->conns[i].be_conn == e.conn) {
                        b->conns[i].peer = e.peer;
                    }
                }
                giii_ble_on_encrypted(b, e.conn, e.mode);
            } else {
                for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++)
                    if (b->conns[i].used && b->conns[i].be_conn == e.conn)
                        b->conns[i].encrypted = false;
            }
            break;
        case EV_MTU:
            giii_ble_on_mtu(b, e.conn, e.value);
            break;
        case EV_WRITE:
            (void)giii_ble_on_write(b, e.conn, e.attr, e.data, e.len);
            break;
        case EV_SUBSCRIBE:
            giii_ble_on_subscribe(b, e.conn, e.attr, e.mode);
            break;
        case EV_RESULT:
            giii_ble_on_gattc_result(b, e.req, e.err, e.data, e.len);
            break;
        case EV_NOTIFY:
            giii_ble_on_notification(b, e.conn, e.attr, e.data, e.len);
            break;
        case EV_RESET:
            atomic_store(&s.overflow, true);
            break;
        default:
            break;
        }
    }
    if (atomic_exchange(&s.overflow, false)) {
        /* Lost control events cannot leave ownership or requests stuck forever. */
        for (unsigned i = 0; i < GIII_BLE_MAX_CONN; i++) {
            if (!b->conns[i].used)
                continue;
            if (b->conns[i].be_conn == UINT16_MAX) {
                giii_ble_addr_t peer = b->conns[i].peer;
                (void)ble_gap_conn_cancel();
                giii_ble_on_connect_failed(b, &peer, GIII_ERR_OVERFLOW);
            } else {
                uint16_t conn = b->conns[i].be_conn;
                (void)disconnect_peer(NULL, conn);
                giii_ble_on_disconnected(b, conn, GIII_ERR_OVERFLOW);
            }
        }
        for (unsigned i = 0; i < GIII_BLE_MAX_ADV; i++) {
            if (b->adv[i].used) {
                (void)advertise(NULL, i, false, NULL, 0, NULL, 0, 0, false);
                b->adv[i].used = false;
            }
        }
    }
    /* Retry broker's scan intent after startup sync (broker records intent). */
    if (atomic_load(&s.ready)) {
        if (b->scanning && !ble_gap_disc_active())
            (void)scan(NULL, true, b->scanning_active);
        if (b->table_dirty)
            (void)giii_ble_gatt_apply(b, false);
    }
    xSemaphoreTake(s.mutex, portMAX_DELAY);
    for (unsigned j = 0; j < CHAR_COUNT; j++) {
        s.map[j].live = false;
    }
    for (unsigned i = 0; i < GIII_BLE_MAX_SERVICES; i++) {
        const giii_ble_svc_t *svc = &b->svcs[i];
        if (!svc->used || !svc->live)
            continue;
        for (unsigned k = 0; k < svc->def.nchars; k++) {
            for (unsigned j = 0; j < CHAR_COUNT; j++) {
                if (s.map[j].logical == svc->attr_base + 1 + k) {
                    s.map[j].live = true;
                    s.map[j].len = svc->vlen[k];
                    memcpy(s.map[j].value, svc->value[k], svc->vlen[k]);
                }
            }
        }
    }
    xSemaphoreGive(s.mutex);
}
#endif
