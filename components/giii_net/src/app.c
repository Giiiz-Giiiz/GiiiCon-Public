#include "giii/net/app.h"
#include <string.h>

static giii_net_app_mailbox_t *mailbox(giii_net_app_t *a, giii_owner_t owner, bool create)
{
    giii_net_app_mailbox_t *free_mail = NULL;
    for (size_t i = 0; i < GIII_NET_APP_OWNERS; i++) {
        if (a->mail[i].used && a->mail[i].owner == owner)
            return &a->mail[i];
        if (!a->mail[i].used && free_mail == NULL)
            free_mail = &a->mail[i];
    }
    if (create && free_mail != NULL) {
        memset(free_mail, 0, sizeof(*free_mail));
        free_mail->used = true;
        free_mail->owner = owner;
        return free_mail;
    }
    return NULL;
}
static void push(giii_net_app_t *a, giii_owner_t owner, const giii_net_app_event_t *event)
{
    if (a == NULL || a->sup == NULL ||
        !giii_sup_has_perm(a->sup, owner,
                           event->source == 1 ? GIII_PERM_NETWORK : GIII_PERM_BLUETOOTH))
        return;
    giii_net_app_mailbox_t *m = mailbox(a, owner, true);
    if (m == NULL)
        return;
    if (m->count == GIII_NET_APP_EVENTS) {
        m->dropped++;
        return;
    }
    m->events[(m->head + m->count) % GIII_NET_APP_EVENTS] = *event;
    m->count++;
}
void giii_net_app_init(giii_net_app_t *a, giii_net_t *net, giii_ble_t *ble)
{
    memset(a, 0, sizeof(*a));
    a->sup = net != NULL ? net->sup : ble != NULL ? ble->sup : NULL;
    a->net = net;
    a->ble = ble;
}
void giii_net_app_socket_event(giii_net_app_t *a, giii_owner_t owner, uint16_t sock, uint8_t event,
                               giii_err_t err)
{
    giii_net_app_event_t ev = {.source = 1, .type = event, .handle = sock, .err = err};
    push(a, owner, &ev);
}
void giii_net_app_ble_event(giii_net_app_t *a, giii_owner_t owner, const giii_ble_event_t *event)
{
    if (event == NULL || event->len > GIII_NET_APP_DATA ||
        (event->len != 0 && event->data == NULL) || (event->adv != NULL && event->adv->len > 31))
        return;
    if (a != NULL && event->type == GIII_BLE_EV_DISCONNECTED) {
        /* Retire old payloads before conn IDs can be reused, even when the mailbox
         * is full. Keep request completions and the terminal disconnect event. */
        giii_net_app_mailbox_t *m = mailbox(a, owner, false);
        if (m != NULL) {
            uint8_t kept = 0;
            for (uint8_t i = 0; i < m->count; i++) {
                giii_net_app_event_t *queued = &m->events[(m->head + i) % GIII_NET_APP_EVENTS];
                if (queued->source == 2 && queued->conn == event->conn &&
                    (queued->type == GIII_BLE_EV_CONNECTED || queued->type == GIII_BLE_EV_NOTIFIED))
                    continue;
                m->events[(m->head + kept) % GIII_NET_APP_EVENTS] = *queued;
                kept++;
            }
            m->count = kept;
        }
    }
    giii_net_app_event_t ev = {.source = 2,
                               .type = event->type,
                               .chr = event->chr,
                               .handle = event->handle,
                               .conn = event->conn,
                               .req = event->req,
                               .len = event->len,
                               .value = event->value,
                               .err = event->err};
    if (ev.len)
        memcpy(ev.data, event->data, ev.len);
    if (event->adv != NULL) {
        ev.has_adv = true;
        ev.adv = *event->adv;
    }
    push(a, owner, &ev);
}
static bool live_event(giii_net_app_t *a, giii_owner_t owner, const giii_net_app_event_t *ev)
{
    if (a->sup == NULL ||
        !giii_sup_has_perm(a->sup, owner,
                           ev->source == 1 ? GIII_PERM_NETWORK : GIII_PERM_BLUETOOTH))
        return false;
    if (ev->source == 1) {
        if (ev->type == GIII_SOCK_EV_CLOSED || ev->type == GIII_SOCK_EV_ERROR)
            return true;
        const giii_sock_t *s = a->net ? giii_net_sock(a->net, ev->handle) : NULL;
        return s != NULL && s->owner == owner;
    }
    if (a->ble == NULL)
        return false;
    unsigned index = ev->handle & 255u;
    uint8_t gen = (uint8_t)(ev->handle >> 8);
    if (ev->type == GIII_BLE_EV_ADV) {
        if (index == 0 || index > GIII_BLE_MAX_SCANS)
            return false;
        const giii_ble_scan_t *s = &a->ble->scans[index - 1];
        return s->used && s->gen == gen && s->owner == owner;
    }
    if (ev->type == GIII_BLE_EV_WRITE || ev->type == GIII_BLE_EV_SUBSCRIBED ||
        ev->type == GIII_BLE_EV_SERVICES) {
        if (index == 0 || index > GIII_BLE_MAX_SERVICES)
            return false;
        const giii_ble_svc_t *s = &a->ble->svcs[index - 1];
        return s->used && s->gen == gen && s->owner == owner;
    }
    if (ev->type == GIII_BLE_EV_CONNECTED || ev->type == GIII_BLE_EV_NOTIFIED) {
        for (size_t i = 0; i < GIII_BLE_MAX_CONN; i++) {
            const giii_ble_conn_t *c = &a->ble->conns[i];
            if (c->used && c->owner == owner && c->be_conn == ev->conn)
                return true;
        }
        return false;
    }
    return true; /* terminal connection/request events are useful after handles retire */
}
giii_err_t giii_net_app_poll(giii_net_app_t *a, giii_owner_t owner, giii_net_app_event_t *out)
{
    if (a == NULL)
        return GIII_ERR_UNSUPPORTED;
    if (out == NULL)
        return GIII_ERR_INVALID_ARG;
    giii_net_app_mailbox_t *m = mailbox(a, owner, false);
    if (m == NULL)
        return GIII_ERR_AGAIN;
    if (m->dropped != 0) {
        memset(out, 0, sizeof(*out));
        out->err = GIII_ERR_NO_MEM;
        out->value = (int32_t)m->dropped;
        m->dropped = 0;
        return GIII_OK;
    }
    while (m->count != 0) {
        *out = m->events[m->head];
        m->head = (uint8_t)((m->head + 1) % GIII_NET_APP_EVENTS);
        m->count--;
        if (live_event(a, owner, out))
            return GIII_OK;
    }
    return GIII_ERR_AGAIN;
}

void giii_net_app_owner_exit(giii_net_app_t *a, giii_owner_t owner)
{
    if (a == NULL)
        return;
    if (a->net != NULL)
        giii_net_owner_exit(a->net, owner);
    if (a->ble != NULL)
        giii_ble_owner_exit(a->ble, owner);
    giii_net_app_mailbox_t *m = mailbox(a, owner, false);
    if (m != NULL)
        memset(m, 0, sizeof(*m));
}
static void net_on_owner_exit(void *ctx, giii_owner_t owner)
{
    giii_net_app_owner_exit(ctx, owner);
}
static void on_revoke(void *ctx, giii_owner_t owner, uint32_t perms)
{
    giii_net_app_t *a = ctx;
    giii_net_app_mailbox_t *m = mailbox(a, owner, false);
    if (m == NULL)
        return;
    /* Clear the whole mailbox: pending data from a revoked capability must not leak.
     * Other capability events can be regenerated by its broker. */
    if (perms & (GIII_PERM_NETWORK | GIII_PERM_BLUETOOTH))
        memset(m, 0, sizeof(*m));
}
giii_err_t giii_net_app_attach(giii_net_app_t *a, giii_supervisor_t *sup)
{
    static const giii_service_header_t ops = {.struct_size = sizeof(giii_service_header_t),
                                              .major = 1,
                                              .maturity = GIII_MATURITY_EXPERIMENTAL};
    if (a == NULL || sup == NULL)
        return GIII_ERR_INVALID_ARG;
    a->sup = sup;
    giii_service_desc_t d = {.name = "giii.net.app",
                             .ops = &ops,
                             .ctx = a,
                             .on_owner_exit = net_on_owner_exit,
                             .on_permission_revoked = on_revoke};
    return giii_registry_add(&sup->services, &d);
}
