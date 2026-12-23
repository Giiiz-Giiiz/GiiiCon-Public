/*
 * Bluetooth LE broker (#17). The OS owns the BLE stack once; apps get owned
 * scans, advertising sets, connections and GATT services, all reclaimed with
 * the app. Generic GAP/GATT is for apps' own purposes (own UUIDs, own
 * devices, phone companions) — no maker registration involved.
 *
 * The ESP32-S3 radio is LE only: Bluetooth Classic (BR/EDR: SPP, A2DP, HFP,
 * Classic-only gamepads) is not available and is reported as unsupported with
 * the reason, never as a failure of the device or a setting. LE Audio
 * (ISO / BAP) is not supported by ESP-IDF on this chip.
 *
 * The stack itself sits behind giii_ble_backend_t (NimBLE is the first
 * candidate). Stacks that cannot change the GATT table while running get the
 * change applied by giii_ble_gatt_apply(): when no link is up, or by
 * re-establishing links when the owner asks for it.
 */
#pragma once

#include "giii/core/supervisor.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool le;
    bool classic;  /* false on ESP32-S3 */
    bool le_audio; /* false: no ISO / LE Audio in ESP-IDF for ESP32-S3 */
    bool central, peripheral, gatt_client, gatt_server;
    bool dynamic_gatt; /* table can change while links are up */
    uint8_t max_connections;
    uint8_t max_adv_sets; /* 1 with legacy advertising */
    uint16_t max_mtu;
    const char *stack; /* "nimble", "fake", ... */
} giii_ble_caps_t;

typedef enum {
    GIII_BT_CLASSIC_SPP = 1,
    GIII_BT_CLASSIC_A2DP = 2,
    GIII_BT_CLASSIC_HFP = 3,
    GIII_BT_CLASSIC_HID = 4,
    GIII_BT_LE_AUDIO = 5,
} giii_bt_feature_t;

/* Why something Bluetooth-related cannot work here, for the UI. */
const char *giii_ble_unsupported_reason(uint8_t feature);

typedef struct {
    uint8_t addr[6];
    uint8_t addr_type;
} giii_ble_addr_t;

typedef struct {
    giii_ble_addr_t peer;
    int8_t rssi;
    bool scan_rsp;
    bool connectable;
    uint8_t len;
    uint8_t data[31];
} giii_ble_adv_report_t;

/* Parsed fields of advertising data. */
typedef struct {
    char name[30];
    uint16_t uuid16[8];
    uint8_t n16;
    uint8_t uuid128[2][16];
    uint8_t n128;
    bool has_manufacturer;
    uint16_t company;
} giii_ble_adv_fields_t;

/* Fails on malformed AD structures (length runs past the end, zero type...). */
giii_err_t giii_ble_adv_parse(const uint8_t *data, uint8_t len, giii_ble_adv_fields_t *out);

typedef struct {
    bool active;     /* request scan responses */
    int8_t rssi_min; /* -127 = any */
    uint16_t uuid16; /* 0 = any */
    bool has_uuid128;
    uint8_t uuid128[16];
    char name_prefix[16]; /* "" = any */
} giii_ble_filter_t;

/* --- GATT server definitions -------------------------------------------------- */

#define GIII_GATT_READ 0x02
#define GIII_GATT_WRITE_NR 0x04
#define GIII_GATT_WRITE 0x08
#define GIII_GATT_NOTIFY 0x10
#define GIII_GATT_INDICATE 0x20
#define GIII_GATT_ENCRYPTED 0x80 /* access needs an encrypted (paired) link */

typedef struct {
    uint8_t uuid[16]; /* 128-bit, little endian as on air */
    bool is16;
    uint16_t uuid16;
} giii_uuid_t;

#define GIII_GATT_MAX_CHARS 8
#define GIII_GATT_VALUE_MAX 64 /* cached read value; larger data goes by notify */

typedef struct {
    giii_uuid_t uuid;
    uint8_t props;
    uint16_t max_len; /* 1..512 */
} giii_gatt_chr_def_t;

typedef struct {
    giii_uuid_t uuid;
    uint8_t nchars;
    giii_gatt_chr_def_t chars[GIII_GATT_MAX_CHARS];
} giii_gatt_svc_def_t;

/* --- backend (the stack) ------------------------------------------------------------ */

typedef struct giii_ble giii_ble_t;

typedef struct {
    giii_err_t (*scan)(void *ctx, bool on, bool active);
    giii_err_t (*adv)(void *ctx, uint8_t set, bool on, const uint8_t *data, uint8_t len,
                      const uint8_t *rsp, uint8_t rsp_len, uint16_t interval_ms, bool connectable);
    giii_err_t (*connect)(void *ctx, const giii_ble_addr_t *peer);
    giii_err_t (*disconnect)(void *ctx, uint16_t conn);
    giii_err_t (*pair_reply)(void *ctx, uint16_t conn, bool accept);
    /* Rebuild the GATT table from the broker (all registered services). */
    giii_err_t (*gatts_apply)(void *ctx, const giii_ble_t *b);
    giii_err_t (*notify)(void *ctx, uint16_t conn, uint16_t attr, const uint8_t *data, uint16_t len,
                         bool indicate);
    /* GATT client operation; the result comes back through giii_ble_on_gattc_result(req). */
    giii_err_t (*gattc)(void *ctx, uint8_t op, uint16_t conn, uint16_t attr, const uint8_t *data,
                        uint16_t len, uint16_t req);
    giii_err_t (*forget_bond)(void *ctx, const giii_ble_addr_t *peer);
    void *ctx;
} giii_ble_backend_t;

typedef enum {
    GIII_GATTC_DISCOVER = 1,
    GIII_GATTC_READ = 2,
    GIII_GATTC_WRITE = 3,
    GIII_GATTC_WRITE_NR = 4,
    GIII_GATTC_SUBSCRIBE = 5,
    GIII_GATTC_UNSUBSCRIBE = 6,
    GIII_GATTC_DISCOVER_CHARS = 7,
    GIII_GATTC_DISCOVER_DESCS = 8,
} giii_gattc_op_t;

/* Discovery result records: tag (1 service, 2 characteristic, 3 descriptor),
 * start/definition handle LE16, end/value handle LE16, properties (0 except
 * characteristic), UUID length (2 or 16), UUID bytes in Bluetooth LE order.
 * DISCOVER finds primary services; CHARS/DESCS scan from attr (or 1) to 0xffff.
 * SUBSCRIBE/UNSUBSCRIBE attr is the discovered CCCD handle. SUBSCRIBE defaults
 * to notify; optional two-byte little-endian CCCD value 1 or 2 selects mode. */

/* --- events to apps --------------------------------------------------------------- */

typedef enum {
    GIII_BLE_EV_ADV = 1, /* report for a scan subscription */
    GIII_BLE_EV_CONNECTED = 2,
    GIII_BLE_EV_DISCONNECTED = 3, /* err: reason */
    GIII_BLE_EV_WRITE = 4,        /* GATT server: peer wrote one of our characteristics */
    GIII_BLE_EV_SUBSCRIBED = 5,   /* value = 1 notify / 2 indicate / 0 off */
    GIII_BLE_EV_GATTC = 6,        /* GATT client result */
    GIII_BLE_EV_NOTIFIED = 7,     /* GATT client: notification from the peer */
    GIII_BLE_EV_SERVICES = 8,     /* the GATT table with our services is live */
} giii_ble_event_type_t;

typedef struct {
    uint8_t type;
    uint16_t handle; /* subscription / connection / service, by type */
    uint16_t conn;
    uint8_t chr;  /* characteristic index for server events */
    uint16_t req; /* GATT client request id */
    int32_t value;
    giii_err_t err;
    const uint8_t *data;
    uint16_t len;
    const giii_ble_adv_report_t *adv;
} giii_ble_event_t;

/* --- broker ---------------------------------------------------------------------------- */

#define GIII_BLE_MAX_SCANS 8
#define GIII_BLE_MAX_ADV 4
#define GIII_BLE_MAX_CONN 4
#define GIII_BLE_MAX_SERVICES 8
#define GIII_BLE_MAX_BONDS 8
#define GIII_BLE_MAX_REQ 8

typedef struct {
    bool used;
    uint8_t gen;
    giii_owner_t owner;
    giii_ble_filter_t f;
} giii_ble_scan_t;

typedef struct {
    bool used;
    uint8_t gen;
    giii_owner_t owner;
    bool connectable;
} giii_ble_advset_t;

typedef struct {
    bool used;
    giii_owner_t owner;
    uint16_t be_conn;
    giii_ble_addr_t peer;
    bool central; /* we initiated */
    bool encrypted;
    bool pairing; /* waiting for the owner's decision */
    uint16_t mtu;
} giii_ble_conn_t;

typedef struct {
    bool used;
    uint8_t gen;
    giii_owner_t owner;
    giii_gatt_svc_def_t def;
    uint16_t attr_base;               /* attr of the service; chars follow at +1.. */
    bool live;                        /* present in the running table */
    uint8_t sub[GIII_GATT_MAX_CHARS]; /* bit per connection slot subscribed */
    uint8_t value[GIII_GATT_MAX_CHARS][GIII_GATT_VALUE_MAX]; /* what a peer reads */
    uint8_t vlen[GIII_GATT_MAX_CHARS];
} giii_ble_svc_t;

typedef struct {
    bool used;
    giii_ble_addr_t peer;
    char app[48]; /* who paired it (for the settings list); the bond itself is OS-wide */
} giii_ble_bond_t;

typedef struct {
    bool used;
    uint16_t id;
    giii_owner_t owner;
    uint16_t conn;
} giii_ble_req_t;

struct giii_ble {
    giii_ble_backend_t be;
    giii_ble_caps_t caps;
    giii_supervisor_t *sup;
    void (*deliver)(void *ctx, giii_owner_t owner, const giii_ble_event_t *ev);
    /* Ask the owner (UI) to approve pairing with a new device; reply with giii_ble_pair_reply(). */
    void (*confirm_pairing)(void *ctx, uint16_t conn, const giii_ble_addr_t *peer,
                            uint32_t passkey);
    void *ctx;
    giii_ble_scan_t scans[GIII_BLE_MAX_SCANS];
    bool scanning, scanning_active;
    giii_ble_advset_t adv[GIII_BLE_MAX_ADV];
    giii_ble_conn_t conns[GIII_BLE_MAX_CONN];
    giii_ble_svc_t svcs[GIII_BLE_MAX_SERVICES];
    bool table_dirty;
    uint32_t table_version;
    giii_ble_bond_t bonds[GIII_BLE_MAX_BONDS];
    giii_ble_req_t reqs[GIII_BLE_MAX_REQ];
    uint16_t next_req;
    uint16_t next_attr;
    uint32_t reports, reports_delivered;
};

typedef struct {
    giii_ble_backend_t backend;
    giii_ble_caps_t caps;
    giii_supervisor_t *sup;
    void (*deliver)(void *ctx, giii_owner_t owner, const giii_ble_event_t *ev);
    void (*confirm_pairing)(void *ctx, uint16_t conn, const giii_ble_addr_t *peer,
                            uint32_t passkey);
    void *ctx;
} giii_ble_config_t;

giii_err_t giii_ble_init(giii_ble_t *b, const giii_ble_config_t *cfg);
giii_err_t giii_ble_attach(giii_ble_t *b);

/* GAP */
giii_err_t giii_ble_scan_start(giii_ble_t *b, giii_owner_t owner, const giii_ble_filter_t *f,
                               uint16_t *out);
giii_err_t giii_ble_scan_stop(giii_ble_t *b, giii_owner_t owner, uint16_t scan);
giii_err_t giii_ble_adv_start(giii_ble_t *b, giii_owner_t owner, const uint8_t *data, uint8_t len,
                              const uint8_t *rsp, uint8_t rsp_len, uint16_t interval_ms,
                              bool connectable, uint16_t *out, char *why, size_t why_len);
giii_err_t giii_ble_adv_stop(giii_ble_t *b, giii_owner_t owner, uint16_t adv);
giii_err_t giii_ble_connect(giii_ble_t *b, giii_owner_t owner, const giii_ble_addr_t *peer,
                            char *why, size_t why_len);
giii_err_t giii_ble_disconnect(giii_ble_t *b, giii_owner_t owner, uint16_t conn);
giii_err_t giii_ble_pair_reply(giii_ble_t *b, uint16_t conn, bool accept);
bool giii_ble_bonded(const giii_ble_t *b, const giii_ble_addr_t *peer);
giii_err_t giii_ble_forget(giii_ble_t *b, const giii_ble_addr_t *peer);

/* GATT server */
giii_err_t giii_ble_gatt_add(giii_ble_t *b, giii_owner_t owner, const giii_gatt_svc_def_t *def,
                             uint16_t *out, char *why, size_t why_len);
giii_err_t giii_ble_gatt_remove(giii_ble_t *b, giii_owner_t owner, uint16_t svc);
/*
 * Brings the running table up to date. With a stack that cannot change it
 * live, this waits for no links unless force is set, in which case links are
 * closed (owners get DISCONNECTED with GIII_ERR_CANCELLED) and come back.
 * Returns GIII_ERR_AGAIN while waiting.
 */
giii_err_t giii_ble_gatt_apply(giii_ble_t *b, bool force);
giii_err_t giii_ble_notify(giii_ble_t *b, giii_owner_t owner, uint16_t svc, uint8_t chr,
                           uint16_t conn, const uint8_t *data, uint16_t len);
uint16_t giii_ble_attr(const giii_ble_t *b, uint16_t svc, uint8_t chr);
/* Value returned when a peer reads the characteristic. */
giii_err_t giii_ble_set_value(giii_ble_t *b, giii_owner_t owner, uint16_t svc, uint8_t chr,
                              const uint8_t *data, uint8_t len);

/* GATT client */
giii_err_t giii_ble_gattc(giii_ble_t *b, giii_owner_t owner, uint8_t op, uint16_t conn,
                          uint16_t attr, const uint8_t *data, uint16_t len, uint16_t *out_req);

/* Stack events (backend -> broker) */
void giii_ble_on_adv(giii_ble_t *b, const giii_ble_adv_report_t *r);
void giii_ble_on_connected(giii_ble_t *b, uint16_t be_conn, const giii_ble_addr_t *peer,
                           bool central, uint8_t adv_set);
void giii_ble_on_disconnected(giii_ble_t *b, uint16_t be_conn, giii_err_t reason);
void giii_ble_on_connect_failed(giii_ble_t *b, const giii_ble_addr_t *peer, giii_err_t reason);
void giii_ble_on_pair_request(giii_ble_t *b, uint16_t be_conn, uint32_t passkey);
void giii_ble_on_encrypted(giii_ble_t *b, uint16_t be_conn, bool bonded);
void giii_ble_on_mtu(giii_ble_t *b, uint16_t be_conn, uint16_t mtu);
/* Peer wrote / subscribed to one of our attributes. Returns an ATT error (0 = ok). */
uint8_t giii_ble_on_write(giii_ble_t *b, uint16_t be_conn, uint16_t attr, const uint8_t *data,
                          uint16_t len);
/* Peer reads one of our attributes: returns the length, or -(ATT error). */
int giii_ble_on_read(giii_ble_t *b, uint16_t be_conn, uint16_t attr, uint8_t *out, uint16_t cap);
void giii_ble_on_subscribe(giii_ble_t *b, uint16_t be_conn, uint16_t attr, uint8_t mode);
void giii_ble_on_gattc_result(giii_ble_t *b, uint16_t req, giii_err_t err, const uint8_t *data,
                              uint16_t len);
void giii_ble_on_notification(giii_ble_t *b, uint16_t be_conn, uint16_t attr, const uint8_t *data,
                              uint16_t len);

void giii_ble_owner_exit(giii_ble_t *b, giii_owner_t owner);

#ifdef __cplusplus
}
#endif
