/* Experimental: app-scoped peer discovery + introduction/message GATT service.
 * UUIDs are supplied by the app; this is data exchange, never package install. */
#pragma once
#include "giii/net/ble.h"
typedef struct {
    uint16_t service, advertisement, scan;
} giii_peer_session_t;
/* Characteristic 0: readable introduction (<=64 bytes).
 * Characteristic 1: write + notify messages (<=512; actual MTU still enforced).
 * UUIDs derive from the service UUID by XORing byte 0 with 1 / 2.
 * Discovery results use the existing BLE event stream; connect/read/write/notify
 * remain broker operations. No automatic pairing, retries, or message persistence. */
giii_err_t giii_peer_open(giii_ble_t *b, giii_owner_t owner, const uint8_t uuid[16],
                          const char *name, const uint8_t *intro, size_t len,
                          giii_peer_session_t *out);
void giii_peer_close(giii_ble_t *b, giii_owner_t owner, const giii_peer_session_t *session);
