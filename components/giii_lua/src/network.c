#include "giii/lua/network.h"
#include "giii/net/peer.h"
#include "giii/net/protocol.h"
#include "lauxlib.h"
#include <string.h>
#define IO_MAX 4096
static giii_net_app_t *app(lua_State *L)
{
    return lua_touserdata(L, lua_upvalueindex(1));
}
static giii_owner_t owner(lua_State *L)
{
    return (giii_owner_t)lua_tointeger(L, lua_upvalueindex(2));
}
static int result(lua_State *L, int32_t err)
{
    if (err < 0) {
        lua_pushnil(L);
        lua_pushinteger(L, err);
        return 2;
    }
    lua_pushinteger(L, err);
    return 1;
}
static uint16_t u16(lua_State *L, int i)
{
    lua_Integer n = luaL_checkinteger(L, i);
    luaL_argcheck(L, n >= 0 && n <= UINT16_MAX, i, "expected 0..65535");
    return (uint16_t)n;
}
static uint8_t u8(lua_State *L, int i)
{
    lua_Integer n = luaL_checkinteger(L, i);
    luaL_argcheck(L, n >= 0 && n <= UINT8_MAX, i, "expected 0..255");
    return (uint8_t)n;
}
static int net_open(lua_State *L)
{
    giii_net_app_t *a = app(L);
    static const char *const kinds[] = {"tcp", "udp", "tls", NULL};
    int kind = luaL_checkoption(L, 1, NULL, kinds) + 1;
    size_t n;
    const char *host = luaL_checklstring(L, 2, &n);
    luaL_argcheck(L, n > 0 && n < 64 && strlen(host) == n, 2, "invalid host");
    uint16_t port = u16(L, 3), h = 0;
    lua_Integer timeout = luaL_optinteger(L, 4, 15000);
    luaL_argcheck(L, timeout >= 0 && timeout <= 60000, 4, "expected 0..60000 ms");
    giii_err_t err = a && a->net ? giii_net_open(a->net, owner(L), (uint8_t)kind, host, port,
                                                 (uint32_t)timeout, &h, NULL, 0)
                                 : GIII_ERR_UNSUPPORTED;
    return result(L, err == GIII_OK ? h : err);
}
static int net_send(lua_State *L)
{
    giii_net_app_t *a = app(L);
    uint16_t h = u16(L, 1);
    size_t n;
    const char *s = luaL_checklstring(L, 2, &n);
    luaL_argcheck(L, n <= IO_MAX, 2, "data exceeds 4096 bytes");
    return result(L, a && a->net ? giii_net_send(a->net, owner(L), h, s, n) : GIII_ERR_UNSUPPORTED);
}
static int net_recv(lua_State *L)
{
    giii_net_app_t *a = app(L);
    uint16_t h = u16(L, 1);
    lua_Integer cap = luaL_optinteger(L, 2, IO_MAX);
    luaL_argcheck(L, cap > 0 && cap <= IO_MAX, 2, "expected 1..4096 bytes");
    luaL_Buffer b;
    char *buf = luaL_buffinitsize(L, &b, (size_t)cap);
    int32_t n =
        a && a->net ? giii_net_recv(a->net, owner(L), h, buf, (size_t)cap) : GIII_ERR_UNSUPPORTED;
    if (n < 0) {
        luaL_pushresultsize(&b, 0);
        lua_pop(L, 1);
        return result(L, n);
    }
    luaL_pushresultsize(&b, (size_t)n);
    return 1;
}
static int net_close(lua_State *L)
{
    giii_net_app_t *a = app(L);
    uint16_t h = u16(L, 1);
    return result(L, a && a->net ? giii_net_close(a->net, owner(L), h) : GIII_ERR_UNSUPPORTED);
}
static int net_capacity(lua_State *L)
{
    giii_net_app_t *a = app(L);
    return result(L, a && a->net ? giii_net_capacity(a->net, owner(L)) : GIII_ERR_UNSUPPORTED);
}
static void integer(lua_State *L, const char *key, lua_Integer value)
{
    lua_pushinteger(L, value);
    lua_setfield(L, -2, key);
}
static int poll_event(lua_State *L)
{
    giii_net_app_event_t ev;
    giii_err_t err = giii_net_app_poll(app(L), owner(L), &ev);
    if (err != GIII_OK)
        return result(L, err);
    lua_newtable(L);
    integer(L, "source", ev.source);
    integer(L, "type", ev.type);
    integer(L, "handle", ev.handle);
    integer(L, "conn", ev.conn);
    integer(L, "chr", ev.chr);
    integer(L, "req", ev.req);
    integer(L, "value", ev.value);
    integer(L, "error", ev.err);
    lua_pushlstring(L, (const char *)ev.data, ev.len);
    lua_setfield(L, -2, "data");
    if (ev.has_adv) {
        lua_pushlstring(L, (const char *)ev.adv.peer.addr, 6);
        lua_setfield(L, -2, "address");
        integer(L, "address_type", ev.adv.peer.addr_type);
        integer(L, "rssi", ev.adv.rssi);
        lua_pushlstring(L, (const char *)ev.adv.data, ev.adv.len);
        lua_setfield(L, -2, "advertisement");
    }
    return 1;
}
static int ble_scan(lua_State *L)
{
    giii_net_app_t *a = app(L);
    giii_ble_filter_t f = {.active = lua_toboolean(L, 1), .rssi_min = -127};
    lua_Integer filter_uuid = luaL_optinteger(L, 2, 0);
    luaL_argcheck(L, filter_uuid >= 0 && filter_uuid <= UINT16_MAX, 2, "expected 0..65535");
    f.uuid16 = (uint16_t)filter_uuid;
    const char *prefix = luaL_optstring(L, 3, "");
    size_t prefix_len = strlen(prefix);
    luaL_argcheck(L, prefix_len < sizeof(f.name_prefix), 3, "prefix too long");
    memcpy(f.name_prefix, prefix, prefix_len + 1);
    uint16_t h = 0;
    giii_err_t err =
        a && a->ble ? giii_ble_scan_start(a->ble, owner(L), &f, &h) : GIII_ERR_UNSUPPORTED;
    return result(L, err == GIII_OK ? h : err);
}
static int ble_scan_stop(lua_State *L)
{
    giii_net_app_t *a = app(L);
    uint16_t h = u16(L, 1);
    return result(L, a && a->ble ? giii_ble_scan_stop(a->ble, owner(L), h) : GIII_ERR_UNSUPPORTED);
}
static int ble_adv(lua_State *L)
{
    giii_net_app_t *a = app(L);
    size_t n, rn;
    const char *s = luaL_checklstring(L, 1, &n), *rsp = luaL_optlstring(L, 2, "", &rn);
    luaL_argcheck(L, n <= 31, 1, "advertisement exceeds 31 bytes");
    luaL_argcheck(L, rn <= 31, 2, "scan response exceeds 31 bytes");
    uint16_t interval = u16(L, 3), h = 0;
    giii_err_t err = a && a->ble ? giii_ble_adv_start(a->ble, owner(L), (const uint8_t *)s,
                                                      (uint8_t)n, (const uint8_t *)rsp, (uint8_t)rn,
                                                      interval, lua_toboolean(L, 4), &h, NULL, 0)
                                 : GIII_ERR_UNSUPPORTED;
    return result(L, err == GIII_OK ? h : err);
}
static int ble_adv_stop(lua_State *L)
{
    giii_net_app_t *a = app(L);
    uint16_t h = u16(L, 1);
    return result(L, a && a->ble ? giii_ble_adv_stop(a->ble, owner(L), h) : GIII_ERR_UNSUPPORTED);
}
static int ble_connect(lua_State *L)
{
    giii_net_app_t *a = app(L);
    size_t n;
    const char *s = luaL_checklstring(L, 1, &n);
    luaL_argcheck(L, n == 6, 1, "address needs 6 bytes");
    giii_ble_addr_t peer = {.addr_type = u8(L, 2)};
    memcpy(peer.addr, s, 6);
    return result(L, a && a->ble ? giii_ble_connect(a->ble, owner(L), &peer, NULL, 0)
                                 : GIII_ERR_UNSUPPORTED);
}
static int ble_disconnect(lua_State *L)
{
    giii_net_app_t *a = app(L);
    uint16_t h = u16(L, 1);
    return result(L, a && a->ble ? giii_ble_disconnect(a->ble, owner(L), h) : GIII_ERR_UNSUPPORTED);
}
static void uuid(lua_State *L, int index, giii_uuid_t *out)
{
    memset(out, 0, sizeof(*out));
    if (lua_isinteger(L, index)) {
        out->is16 = true;
        out->uuid16 = u16(L, index);
    } else {
        size_t n;
        const char *s = luaL_checklstring(L, index, &n);
        luaL_argcheck(L, n == 16, index, "UUID needs 16 little-endian bytes");
        memcpy(out->uuid, s, 16);
    }
}
static int ble_service(lua_State *L)
{
    giii_net_app_t *a = app(L);
    giii_gatt_svc_def_t def = {0};
    uuid(L, 1, &def.uuid);
    luaL_checktype(L, 2, LUA_TTABLE);
    size_t n = lua_rawlen(L, 2);
    luaL_argcheck(L, n > 0 && n <= GIII_GATT_MAX_CHARS, 2, "expected 1..8 characteristics");
    def.nchars = (uint8_t)n;
    for (size_t i = 0; i < n; i++) {
        lua_rawgeti(L, 2, (lua_Integer)i + 1);
        luaL_checktype(L, -1, LUA_TTABLE);
        lua_getfield(L, -1, "uuid");
        uuid(L, -1, &def.chars[i].uuid);
        lua_pop(L, 1);
        lua_getfield(L, -1, "properties");
        def.chars[i].props = u8(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "max_length");
        def.chars[i].max_len = u16(L, -1);
        lua_pop(L, 2);
    }
    uint16_t h = 0;
    giii_err_t err =
        a && a->ble ? giii_ble_gatt_add(a->ble, owner(L), &def, &h, NULL, 0) : GIII_ERR_UNSUPPORTED;
    return result(L, err == GIII_OK ? h : err);
}
static int ble_service_remove(lua_State *L)
{
    giii_net_app_t *a = app(L);
    uint16_t h = u16(L, 1);
    return result(L,
                  a && a->ble ? giii_ble_gatt_remove(a->ble, owner(L), h) : GIII_ERR_UNSUPPORTED);
}
static int ble_apply(lua_State *L)
{
    giii_net_app_t *a = app(L);
    if (a && a->ble &&
        (a->ble->sup == NULL || !giii_sup_has_perm(a->ble->sup, owner(L), GIII_PERM_BLUETOOTH)))
        return result(L, GIII_ERR_DENIED);
    /* Apps may not force-disconnect other owners. */
    return result(L, a && a->ble ? giii_ble_gatt_apply(a->ble, false) : GIII_ERR_UNSUPPORTED);
}
static int ble_value(lua_State *L)
{
    giii_net_app_t *a = app(L);
    uint16_t h = u16(L, 1);
    uint8_t chr = u8(L, 2);
    size_t n;
    const char *s = luaL_checklstring(L, 3, &n);
    luaL_argcheck(L, n <= 64, 3, "value exceeds 64 bytes");
    return result(L, a && a->ble ? giii_ble_set_value(a->ble, owner(L), h, chr, (const uint8_t *)s,
                                                      (uint8_t)n)
                                 : GIII_ERR_UNSUPPORTED);
}
static int ble_notify(lua_State *L)
{
    giii_net_app_t *a = app(L);
    uint16_t h = u16(L, 1);
    uint8_t chr = u8(L, 2);
    uint16_t conn = u16(L, 3);
    size_t n;
    const char *s = luaL_checklstring(L, 4, &n);
    luaL_argcheck(L, n <= 512, 4, "data exceeds 512 bytes");
    return result(L, a && a->ble ? giii_ble_notify(a->ble, owner(L), h, chr, conn,
                                                   (const uint8_t *)s, (uint16_t)n)
                                 : GIII_ERR_UNSUPPORTED);
}
static int ble_request(lua_State *L)
{
    giii_net_app_t *a = app(L);
    uint8_t op = u8(L, 1);
    uint16_t conn = u16(L, 2), attr = u16(L, 3), req = 0;
    size_t n;
    const char *s = luaL_optlstring(L, 4, "", &n);
    luaL_argcheck(L, n <= 512, 4, "data exceeds 512 bytes");
    giii_err_t err = a && a->ble ? giii_ble_gattc(a->ble, owner(L), op, conn, attr,
                                                  (const uint8_t *)s, (uint16_t)n, &req)
                                 : GIII_ERR_UNSUPPORTED;
    return result(L, err == GIII_OK ? req : err);
}
static int peer_open(lua_State *L)
{
    giii_net_app_t *a = app(L);
    size_t n, intro_len;
    const char *id = luaL_checklstring(L, 1, &n);
    luaL_argcheck(L, n == 16, 1, "UUID needs 16 bytes");
    size_t name_len;
    const char *name = luaL_checklstring(L, 2, &name_len);
    luaL_argcheck(L, name_len <= 8 && strlen(name) == name_len, 2, "name needs 0..8 bytes");
    const char *intro = luaL_optlstring(L, 3, "", &intro_len);
    luaL_argcheck(L, intro_len <= 64, 3, "introduction exceeds 64 bytes");
    giii_peer_session_t session;
    giii_err_t err = a && a->ble ? giii_peer_open(a->ble, owner(L), (const uint8_t *)id, name,
                                                  (const uint8_t *)intro, intro_len, &session)
                                 : GIII_ERR_UNSUPPORTED;
    if (err != GIII_OK)
        return result(L, err);
    lua_pushinteger(L, session.service);
    lua_pushinteger(L, session.advertisement);
    lua_pushinteger(L, session.scan);
    return 3;
}
static int peer_close(lua_State *L)
{
    giii_net_app_t *a = app(L);
    giii_peer_session_t s = {.service = u16(L, 1), .advertisement = u16(L, 2), .scan = u16(L, 3)};
    if (a == NULL || a->ble == NULL)
        return result(L, GIII_ERR_UNSUPPORTED);
    giii_peer_close(a->ble, owner(L), &s);
    return result(L, GIII_OK);
}
#define PROTOCOL_MT "giii.net.protocol"
static giii_protocol_t *protocol(lua_State *L)
{
    return luaL_checkudata(L, 1, PROTOCOL_MT);
}
static int64_t protocol_now(giii_net_t *net)
{
    const giii_platform_t *p = net->sup != NULL ? net->sup->cfg.platform : NULL;
    return p != NULL && p->monotonic_us != NULL ? p->monotonic_us(p->ctx) : 0;
}
static int protocol_close(lua_State *L)
{
    giii_protocol_close(protocol(L));
    return result(L, GIII_OK);
}
static int protocol_tick(lua_State *L)
{
    giii_protocol_t *p = protocol(L);
    if (p->net == NULL)
        return result(L, GIII_ERR_STATE);
    giii_protocol_tick(p, protocol_now(p->net));
    if (p->state == GIII_PROTOCOL_FAILED)
        return result(L, p->err);
    lua_pushinteger(L, p->state);
    lua_pushinteger(L, p->status);
    return 2;
}
static int protocol_read(lua_State *L)
{
    giii_protocol_t *p = protocol(L);
    lua_Integer cap = luaL_optinteger(L, 2, IO_MAX);
    luaL_argcheck(L, cap > 0 && cap <= IO_MAX, 2, "expected 1..4096 bytes");
    luaL_Buffer b;
    char *dst = luaL_buffinitsize(L, &b, (size_t)cap);
    uint8_t opcode = 0;
    int32_t n = giii_protocol_recv(p, dst, (size_t)cap, &opcode);
    if (n < 0) {
        luaL_pushresultsize(&b, 0);
        lua_pop(L, 1);
        return result(L, n);
    }
    luaL_pushresultsize(&b, (size_t)n);
    lua_pushinteger(L, opcode);
    return 2;
}
static int protocol_send(lua_State *L)
{
    giii_protocol_t *p = protocol(L);
    uint8_t opcode = u8(L, 2);
    size_t n, mn;
    const char *data = luaL_checklstring(L, 3, &n), *mask = luaL_checklstring(L, 4, &mn);
    luaL_argcheck(L, n <= IO_MAX, 3, "data exceeds 4096 bytes");
    luaL_argcheck(L, mn == 4, 4, "fresh random mask needs 4 bytes");
    return result(L, giii_protocol_send(p, opcode, (const uint8_t *)mask, data, n));
}
static int protocol_open(lua_State *L, uint8_t kind)
{
    giii_net_app_t *a = app(L);
    size_t hn, pn, nn = 0;
    const char *host = luaL_checklstring(L, 1, &hn), *path = luaL_checklstring(L, 2, &pn);
    luaL_argcheck(L, hn > 0 && hn < 64 && strlen(host) == hn, 1, "invalid host");
    luaL_argcheck(L, pn > 0 && pn < 1024 && strlen(path) == pn, 2, "invalid path");
    const char *nonce = NULL;
    if (kind == GIII_PROTOCOL_WS) {
        nonce = luaL_checklstring(L, 3, &nn);
        luaL_argcheck(L, nn == 16, 3, "fresh random nonce needs 16 bytes");
    }
    int port_arg = kind == GIII_PROTOCOL_WS ? 4 : 3;
    lua_Integer port = luaL_optinteger(L, port_arg, 443),
                timeout = luaL_optinteger(L, port_arg + 1, 15000);
    luaL_argcheck(L, port > 0 && port <= UINT16_MAX, port_arg, "expected 1..65535");
    luaL_argcheck(L, timeout > 0 && timeout <= 60000, port_arg + 1, "expected 1..60000 ms");
    if (a == NULL || a->net == NULL)
        return result(L, GIII_ERR_UNSUPPORTED);
    /* Lua's budgeted allocator accounts the bounded buffers before any socket opens. */
    giii_protocol_t *p = lua_newuserdatauv(L, sizeof(*p), 0);
    memset(p, 0, sizeof(*p));
    luaL_setmetatable(L, PROTOCOL_MT);
    giii_err_t err =
        giii_protocol_open(p, a->net, owner(L), kind, host, (uint16_t)port, path,
                           (const uint8_t *)nonce, protocol_now(a->net), (uint32_t)timeout);
    if (err != GIII_OK) {
        giii_protocol_close(p);
        lua_pop(L, 1);
        return result(L, err);
    }
    return 1;
}
static int http_open(lua_State *L)
{
    return protocol_open(L, GIII_PROTOCOL_HTTP);
}
static int ws_open(lua_State *L)
{
    return protocol_open(L, GIII_PROTOCOL_WS);
}
static void table(lua_State *L, const char *name, const luaL_Reg *f, giii_net_app_t *a,
                  giii_owner_t o)
{
    lua_newtable(L);
    lua_pushlightuserdata(L, a);
    lua_pushinteger(L, o);
    luaL_setfuncs(L, f, 2);
    lua_setfield(L, -2, name);
}
void giii_lua_network_register(lua_State *L, giii_net_app_t *a, giii_owner_t o)
{
    if (luaL_newmetatable(L, PROTOCOL_MT)) {
        static const luaL_Reg methods[] = {{"tick", protocol_tick},
                                           {"read", protocol_read},
                                           {"send", protocol_send},
                                           {"close", protocol_close},
                                           {NULL, NULL}};
        lua_newtable(L);
        luaL_setfuncs(L, methods, 0);
        lua_setfield(L, -2, "__index");
        lua_pushcfunction(L, protocol_close);
        lua_setfield(L, -2, "__gc");
        lua_pushliteral(L, "protected");
        lua_setfield(L, -2, "__metatable");
    }
    lua_pop(L, 1);
    static const luaL_Reg net[] = {
        {"open", net_open},   {"send", net_send},         {"recv", net_recv},
        {"close", net_close}, {"capacity", net_capacity}, {"http_open", http_open},
        {"ws_open", ws_open}, {"poll", poll_event},       {NULL, NULL}};
    static const luaL_Reg ble[] = {{"scan", ble_scan},       {"scan_stop", ble_scan_stop},
                                   {"advertise", ble_adv},   {"advertise_stop", ble_adv_stop},
                                   {"connect", ble_connect}, {"disconnect", ble_disconnect},
                                   {"service", ble_service}, {"service_remove", ble_service_remove},
                                   {"apply", ble_apply},     {"set_value", ble_value},
                                   {"notify", ble_notify},   {"request", ble_request},
                                   {"poll", poll_event},     {NULL, NULL}};
    static const luaL_Reg peer[] = {{"open", peer_open}, {"close", peer_close}, {NULL, NULL}};
    table(L, "net", net, a, o);
    table(L, "ble", ble, a, o);
    table(L, "peer", peer, a, o);
    lua_getfield(L, -1, "peer");
    lua_pushliteral(L, "Experimental");
    lua_setfield(L, -2, "maturity");
    lua_pop(L, 1);
}
