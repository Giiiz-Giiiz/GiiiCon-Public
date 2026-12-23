/* Bounded app-facing event mailbox. Experimental peer helpers use the BLE broker. */
#pragma once
#include "giii/net/ble.h"
#include "giii/net/net.h"
#define GIII_NET_APP_EVENTS 4
#define GIII_NET_APP_OWNERS 4
#define GIII_NET_APP_DATA 512
/* socket source=1, BLE source=2; data is copied before backend callbacks return. */
typedef struct {
    uint8_t source, type, chr;
    uint16_t handle, conn, req, len;
    int32_t value;
    giii_err_t err;
    bool has_adv;
    giii_ble_adv_report_t adv;
    uint8_t data[GIII_NET_APP_DATA];
} giii_net_app_event_t;
typedef struct {
    bool used;
    giii_owner_t owner;
    uint8_t head, count;
    uint32_t dropped;
    giii_net_app_event_t events[GIII_NET_APP_EVENTS];
} giii_net_app_mailbox_t;
typedef struct {
    giii_supervisor_t *sup;
    giii_net_t *net;
    giii_ble_t *ble;
    giii_net_app_mailbox_t mail[GIII_NET_APP_OWNERS];
} giii_net_app_t;
void giii_net_app_init(giii_net_app_t *a, giii_net_t *net, giii_ble_t *ble);
giii_err_t giii_net_app_attach(giii_net_app_t *a, giii_supervisor_t *sup);
/* Forward the existing broker deliver callbacks here (their ctx can hold this facade). */
void giii_net_app_socket_event(giii_net_app_t *a, giii_owner_t owner, uint16_t sock, uint8_t event,
                               giii_err_t err);
void giii_net_app_ble_event(giii_net_app_t *a, giii_owner_t owner, const giii_ble_event_t *event);
giii_err_t giii_net_app_poll(giii_net_app_t *a, giii_owner_t owner, giii_net_app_event_t *out);
/* Also called on Lua reload, when the supervisor owner stays alive. */
void giii_net_app_owner_exit(giii_net_app_t *a, giii_owner_t owner);
