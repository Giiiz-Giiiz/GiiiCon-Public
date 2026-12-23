#include "giii/wasm/network.h"
#include <string.h>
#define CONTEXT                                                                                    \
    giii_owner_t o;                                                                                \
    giii_net_app_t *a = giii_wasm_network_context(e, &o)
#define NET                                                                                        \
    if (a == NULL || a->net == NULL)                                                               \
    return GIII_ERR_UNSUPPORTED
#define BLE                                                                                        \
    if (a == NULL || a->ble == NULL)                                                               \
    return GIII_ERR_UNSUPPORTED
#define HANDLE(h)                                                                                  \
    if ((h) < 0 || (h) > UINT16_MAX)                                                               \
    return GIII_ERR_INVALID_ARG
static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}
static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}
int32_t giii_wasm_net_open(wasm_exec_env_t e, int32_t kind, uint32_t ptr, uint32_t len,
                           int32_t port, int32_t timeout)
{
    CONTEXT;
    NET;
    if (kind < 1 || kind > 3 || len == 0 || len >= 64 || port <= 0 || port > UINT16_MAX ||
        timeout < 0 || timeout > 60000)
        return GIII_ERR_INVALID_ARG;
    const char *src = giii_wasm_network_guest(e, ptr, len);
    if (src == NULL)
        return GIII_ERR_INVALID_ARG;
    if (memchr(src, 0, len) != NULL)
        return GIII_ERR_INVALID_ARG;
    char host[64];
    memcpy(host, src, len);
    host[len] = 0;
    uint16_t h;
    giii_err_t err = giii_net_open(a->net, o, (uint8_t)kind, host, (uint16_t)port,
                                   (uint32_t)timeout, &h, NULL, 0);
    return err == GIII_OK ? h : err;
}
int32_t giii_wasm_net_send(wasm_exec_env_t e, int32_t h, uint32_t ptr, uint32_t len)
{
    CONTEXT;
    NET;
    HANDLE(h);
    if (len > 4096)
        return GIII_ERR_INVALID_ARG;
    void *p = giii_wasm_network_guest(e, ptr, len);
    if (p == NULL)
        return GIII_ERR_INVALID_ARG;
    return giii_net_send(a->net, o, (uint16_t)h, p, len);
}
int32_t giii_wasm_net_recv(wasm_exec_env_t e, int32_t h, uint32_t ptr, uint32_t len)
{
    CONTEXT;
    NET;
    HANDLE(h);
    if (len == 0 || len > 4096)
        return GIII_ERR_INVALID_ARG;
    void *p = giii_wasm_network_guest(e, ptr, len);
    if (p == NULL)
        return GIII_ERR_INVALID_ARG;
    return giii_net_recv(a->net, o, (uint16_t)h, p, len);
}
int32_t giii_wasm_net_close(wasm_exec_env_t e, int32_t h)
{
    CONTEXT;
    NET;
    HANDLE(h);
    return giii_net_close(a->net, o, (uint16_t)h);
}
int32_t giii_wasm_net_poll(wasm_exec_env_t e, uint32_t ptr, uint32_t cap)
{
    CONTEXT;
    if (a == NULL)
        return GIII_ERR_UNSUPPORTED;
    if (cap < 575)
        return GIII_ERR_INVALID_ARG;
    uint8_t *p = giii_wasm_network_guest(e, ptr, 575);
    if (p == NULL)
        return GIII_ERR_INVALID_ARG;
    giii_net_app_event_t ev;
    giii_err_t err = giii_net_app_poll(a, o, &ev);
    if (err != GIII_OK)
        return err;
    memset(p, 0, 32);
    p[0] = ev.source;
    p[1] = ev.type;
    p[2] = ev.chr;
    p[3] = ev.has_adv;
    put16(p + 4, ev.handle);
    put16(p + 6, ev.conn);
    put16(p + 8, ev.req);
    put16(p + 10, ev.len);
    put32(p + 12, (uint32_t)ev.value);
    put32(p + 16, (uint32_t)ev.err);
    memcpy(p + 32, ev.data, ev.len);
    if (ev.has_adv) {
        memcpy(p + 20, ev.adv.peer.addr, 6);
        p[26] = ev.adv.peer.addr_type;
        p[27] = (uint8_t)ev.adv.rssi;
        p[28] = ev.adv.len;
        p[29] = ev.adv.connectable;
        p[30] = ev.adv.scan_rsp;
        memcpy(p + 32 + ev.len, ev.adv.data, ev.adv.len);
    }
    return 32 + ev.len + (ev.has_adv ? ev.adv.len : 0);
}
int32_t giii_wasm_ble_scan(wasm_exec_env_t e, int32_t active, int32_t uuid)
{
    CONTEXT;
    BLE;
    HANDLE(uuid);
    giii_ble_filter_t f = {.active = active != 0, .rssi_min = -127, .uuid16 = (uint16_t)uuid};
    uint16_t h;
    giii_err_t err = giii_ble_scan_start(a->ble, o, &f, &h);
    return err == GIII_OK ? h : err;
}
int32_t giii_wasm_ble_scan_stop(wasm_exec_env_t e, int32_t h)
{
    CONTEXT;
    BLE;
    HANDLE(h);
    return giii_ble_scan_stop(a->ble, o, (uint16_t)h);
}
int32_t giii_wasm_ble_adv(wasm_exec_env_t e, uint32_t ptr, uint32_t len, uint32_t rsp,
                          uint32_t rlen, int32_t interval, int32_t connectable)
{
    CONTEXT;
    BLE;
    if (len > 31 || rlen > 31 || interval < 0 || interval > UINT16_MAX)
        return GIII_ERR_INVALID_ARG;
    const uint8_t *p = giii_wasm_network_guest(e, ptr, len),
                  *r = giii_wasm_network_guest(e, rsp, rlen);
    if (p == NULL || r == NULL)
        return GIII_ERR_INVALID_ARG;
    uint16_t h;
    giii_err_t err = giii_ble_adv_start(a->ble, o, p, (uint8_t)len, r, (uint8_t)rlen,
                                        (uint16_t)interval, connectable != 0, &h, NULL, 0);
    return err == GIII_OK ? h : err;
}
int32_t giii_wasm_ble_adv_stop(wasm_exec_env_t e, int32_t h)
{
    CONTEXT;
    BLE;
    HANDLE(h);
    return giii_ble_adv_stop(a->ble, o, (uint16_t)h);
}
int32_t giii_wasm_ble_connect(wasm_exec_env_t e, uint32_t ptr, int32_t type)
{
    CONTEXT;
    BLE;
    if (type < 0 || type > 1)
        return GIII_ERR_INVALID_ARG;
    const uint8_t *p = giii_wasm_network_guest(e, ptr, 6);
    if (p == NULL)
        return GIII_ERR_INVALID_ARG;
    giii_ble_addr_t peer = {.addr_type = (uint8_t)type};
    memcpy(peer.addr, p, 6);
    return giii_ble_connect(a->ble, o, &peer, NULL, 0);
}
int32_t giii_wasm_ble_disconnect(wasm_exec_env_t e, int32_t h)
{
    CONTEXT;
    BLE;
    HANDLE(h);
    return giii_ble_disconnect(a->ble, o, (uint16_t)h);
}
static bool parse_uuid(const uint8_t *p, giii_uuid_t *u)
{
    if (p[0] > 1 || p[1] != 0)
        return false;
    memset(u, 0, sizeof(*u));
    u->is16 = p[0] != 0;
    u->uuid16 = get16(p + 2);
    memcpy(u->uuid, p + 2, 16);
    return true;
}
int32_t giii_wasm_ble_service(wasm_exec_env_t e, uint32_t ptr, uint32_t len)
{
    CONTEXT;
    BLE;
    if (len < 40 || len > 187)
        return GIII_ERR_INVALID_ARG;
    const uint8_t *p = giii_wasm_network_guest(e, ptr, len);
    if (p == NULL)
        return GIII_ERR_INVALID_ARG;
    giii_gatt_svc_def_t def = {0};
    if (!parse_uuid(p, &def.uuid))
        return GIII_ERR_INVALID_ARG;
    def.nchars = p[18];
    if (def.nchars == 0 || def.nchars > 8 || len != 19u + 21u * def.nchars)
        return GIII_ERR_INVALID_ARG;
    for (uint8_t i = 0; i < def.nchars; i++) {
        const uint8_t *c = p + 19 + 21 * (size_t)i;
        if (!parse_uuid(c, &def.chars[i].uuid))
            return GIII_ERR_INVALID_ARG;
        def.chars[i].props = c[18];
        def.chars[i].max_len = get16(c + 19);
    }
    uint16_t h;
    giii_err_t err = giii_ble_gatt_add(a->ble, o, &def, &h, NULL, 0);
    return err == GIII_OK ? h : err;
}
int32_t giii_wasm_ble_service_remove(wasm_exec_env_t e, int32_t h)
{
    CONTEXT;
    BLE;
    HANDLE(h);
    return giii_ble_gatt_remove(a->ble, o, (uint16_t)h);
}
int32_t giii_wasm_ble_apply(wasm_exec_env_t e)
{
    CONTEXT;
    BLE;
    if (a->ble->sup == NULL || !giii_sup_has_perm(a->ble->sup, o, GIII_PERM_BLUETOOTH))
        return GIII_ERR_DENIED;
    return giii_ble_gatt_apply(a->ble, false);
}
int32_t giii_wasm_ble_value(wasm_exec_env_t e, int32_t svc, int32_t chr, uint32_t ptr, uint32_t len)
{
    CONTEXT;
    BLE;
    HANDLE(svc);
    if (chr < 0 || chr > 7 || len > 64)
        return GIII_ERR_INVALID_ARG;
    const uint8_t *p = giii_wasm_network_guest(e, ptr, len);
    if (p == NULL)
        return GIII_ERR_INVALID_ARG;
    return giii_ble_set_value(a->ble, o, (uint16_t)svc, (uint8_t)chr, p, (uint8_t)len);
}
int32_t giii_wasm_ble_notify(wasm_exec_env_t e, int32_t svc, int32_t chr, int32_t conn,
                             uint32_t ptr, uint32_t len)
{
    CONTEXT;
    BLE;
    HANDLE(svc);
    HANDLE(conn);
    if (chr < 0 || chr > 7 || len > 512)
        return GIII_ERR_INVALID_ARG;
    const uint8_t *p = giii_wasm_network_guest(e, ptr, len);
    if (p == NULL)
        return GIII_ERR_INVALID_ARG;
    return giii_ble_notify(a->ble, o, (uint16_t)svc, (uint8_t)chr, (uint16_t)conn, p,
                           (uint16_t)len);
}
int32_t giii_wasm_ble_request(wasm_exec_env_t e, int32_t op, int32_t conn, int32_t attr,
                              uint32_t ptr, uint32_t len)
{
    CONTEXT;
    BLE;
    HANDLE(conn);
    HANDLE(attr);
    if (op < 1 || op > 8 || len > 512)
        return GIII_ERR_INVALID_ARG;
    const uint8_t *p = giii_wasm_network_guest(e, ptr, len);
    if (p == NULL)
        return GIII_ERR_INVALID_ARG;
    uint16_t req;
    giii_err_t err = giii_ble_gattc(a->ble, o, (uint8_t)op, (uint16_t)conn, (uint16_t)attr, p,
                                    (uint16_t)len, &req);
    return err == GIII_OK ? req : err;
}
