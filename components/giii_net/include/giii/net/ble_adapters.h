/* Experimental BLE profiles. Discovery is explicit: callers pass the report map,
 * report value handle and CCCD from GATT discovery; no handle + 1 assumption. */
#pragma once
#include "giii/input/adapters.h"
#include "giii/net/ble.h"
#include "giii/net/blemidi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    giii_ble_t *ble;
    giii_owner_t owner;
    uint16_t conn, report, cccd, request;
    uint8_t report_id;
    bool open;
    giii_hid_input_t input;
} giii_ble_hid_t;

giii_err_t giii_ble_hid_open(giii_ble_hid_t *h, giii_ble_t *ble, giii_owner_t owner,
                             giii_input_router_t *router, uint16_t conn, uint16_t report,
                             uint16_t cccd, uint8_t report_id, const char *name, const uint8_t *map,
                             size_t map_len, char *why, size_t why_len);
giii_err_t giii_ble_hid_event(giii_ble_hid_t *h, const giii_ble_event_t *ev, int64_t now_us);
void giii_ble_hid_close(giii_ble_hid_t *h);
/* Call each OS tick as well as forwarding events: exit/revoke can suppress app
 * delivery, but must still neutralise the router device immediately. */
void giii_ble_hid_poll(giii_ble_hid_t *h);

typedef struct {
    giii_ble_t *ble;
    giii_owner_t owner;
    uint16_t conn, service, attr, cccd, request;
    bool open, server;
    giii_blemidi_dec_t decoder[GIII_BLE_MAX_CONN];
    uint16_t decoder_conn[GIII_BLE_MAX_CONN];
    giii_blemidi_cb receive;
    void *ctx;
} giii_ble_midi_t;

giii_err_t giii_ble_midi_server(giii_ble_midi_t *m, giii_ble_t *ble, giii_owner_t owner,
                                giii_blemidi_cb receive, void *ctx);
giii_err_t giii_ble_midi_client(giii_ble_midi_t *m, giii_ble_t *ble, giii_owner_t owner,
                                uint16_t conn, uint16_t attr, uint16_t cccd,
                                giii_blemidi_cb receive, void *ctx);
giii_err_t giii_ble_midi_event(giii_ble_midi_t *m, const giii_ble_event_t *ev);
giii_err_t giii_ble_midi_send(giii_ble_midi_t *m, uint16_t conn, uint16_t timestamp_ms,
                              const uint8_t *msg, size_t len);
void giii_ble_midi_close(giii_ble_midi_t *m);
void giii_ble_midi_poll(giii_ble_midi_t *m);

#ifdef __cplusplus
}
#endif
