#include "giii/lua/network.h"
#include "giii/net/peer.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii/wasm/runtime.h"
#include "giii_test.h"
#include "lauxlib.h"
#include "lualib.h"
static giii_platform_fake_t fake;
static giii_platform_t platform;
static giii_supervisor_t sup;
static giii_app_instance_t instances[4];
static giii_net_t net;
static giii_ble_t ble;
static giii_net_app_t facade;
static giii_owner_t owner_a, owner_b;
static int closed;
static giii_err_t create(void *ctx, giii_app_instance_t *app, void **state)
{
    (void)ctx;
    *state = app;
    return GIII_OK;
}
static giii_err_t deliver(void *ctx, giii_app_instance_t *app, void *state, const giii_event_t *ev)
{
    (void)ctx;
    (void)app;
    (void)state;
    (void)ev;
    return GIII_OK;
}
static int open_sock(void *ctx, uint8_t kind, const char *host, uint16_t port)
{
    (void)ctx;
    (void)kind;
    (void)host;
    (void)port;
    return 1;
}
static uint8_t poll_sock(void *ctx, int id, uint32_t *readable, uint32_t *writable, giii_err_t *err)
{
    (void)ctx;
    (void)id;
    *readable = 0;
    *writable = 4096;
    *err = GIII_OK;
    return GIII_SOCK_ST_CONNECTED;
}
static int32_t send_sock(void *ctx, int id, const void *data, size_t len)
{
    (void)ctx;
    (void)id;
    (void)data;
    return (int32_t)len;
}
static void close_sock(void *ctx, int id)
{
    (void)ctx;
    (void)id;
    closed++;
}
static giii_err_t scan(void *ctx, bool on, bool active)
{
    (void)ctx;
    (void)on;
    (void)active;
    return GIII_OK;
}
static giii_err_t adv(void *ctx, uint8_t set, bool on, const uint8_t *data, uint8_t len,
                      const uint8_t *rsp, uint8_t rsp_len, uint16_t interval, bool connectable)
{
    (void)ctx;
    (void)set;
    (void)on;
    (void)data;
    (void)len;
    (void)rsp;
    (void)rsp_len;
    (void)interval;
    (void)connectable;
    return GIII_OK;
}
static giii_err_t apply(void *ctx, const giii_ble_t *b)
{
    (void)ctx;
    (void)b;
    return GIII_OK;
}
static void setup(void)
{
    giii_platform_fake_init(&fake, &platform);
    giii_supervisor_config_t cfg = {
        .platform = &platform, .max_apps = 4, .mem_pool_bytes = 4u << 20};
    CHECK(giii_sup_init(&sup, &cfg, instances) == GIII_OK);
    static const giii_runtime_t rt = {.name = "bindings", .create = create, .deliver = deliver};
    CHECK(giii_sup_add_runtime(&sup, &rt) == GIII_OK);
    static const giii_app_desc_t a = {.id = "dev.net.a",
                                      .sdk_min = GIII_SDK_VERSION,
                                      .runtime = "bindings",
                                      .permissions = GIII_PERM_NETWORK | GIII_PERM_BLUETOOTH};
    static const giii_app_desc_t b = {.id = "dev.net.b",
                                      .sdk_min = GIII_SDK_VERSION,
                                      .runtime = "bindings",
                                      .permissions = GIII_PERM_NETWORK | GIII_PERM_BLUETOOTH};
    CHECK(giii_sup_launch(&sup, &a, true, &owner_a, NULL, 0) == GIII_OK);
    CHECK(giii_sup_launch(&sup, &b, false, &owner_b, NULL, 0) == GIII_OK);
    CHECK(giii_sup_grant(&sup, owner_a, a.permissions) == GIII_OK);
    CHECK(giii_sup_grant(&sup, owner_b, b.permissions) == GIII_OK);
    giii_net_config_t nc = {.sup = &sup,
                            .max_per_app = 1,
                            .backend = {.open = open_sock,
                                        .poll = poll_sock,
                                        .send = send_sock,
                                        .close = close_sock,
                                        .max_sockets = 2,
                                        .tls = true}};
    CHECK(giii_net_init(&net, &nc) == GIII_OK);
    CHECK(giii_net_attach(&net) == GIII_OK);
    giii_ble_config_t bc = {.sup = &sup,
                            .caps = {.le = true,
                                     .central = true,
                                     .peripheral = true,
                                     .gatt_server = true,
                                     .max_adv_sets = 1,
                                     .max_connections = 2,
                                     .max_mtu = 512},
                            .backend = {.scan = scan, .adv = adv, .gatts_apply = apply}};
    CHECK(giii_ble_init(&ble, &bc) == GIII_OK);
    CHECK(giii_ble_attach(&ble) == GIII_OK);
    giii_net_app_init(&facade, &net, &ble);
    CHECK(giii_net_app_attach(&facade, &sup) == GIII_OK);
    closed = 0;
}
static lua_State *state(giii_owner_t owner)
{
    lua_State *L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1);
    lua_pop(L, 1);
    luaL_requiref(L, "string", luaopen_string, 1);
    lua_pop(L, 1);
    lua_newtable(L);
    giii_lua_network_register(L, &facade, owner);
    lua_setglobal(L, "giii");
    return L;
}
static void script(lua_State *L, const char *source)
{
    int err = luaL_dostring(L, source);
    if (err != LUA_OK)
        fprintf(stderr, "%s\n", lua_tostring(L, -1));
    CHECK(err == LUA_OK);
}
static void test_lua_permissions_quota_validation(void)
{
    setup();
    lua_State *a = state(owner_a), *b = state(owner_b);
    script(a,
           "sock=assert(giii.net.open('tcp','example.com',443)); local "
           "h,e=giii.net.open('tcp','example.com',443); assert(h==nil and e<0); assert(not "
           "pcall(giii.net.open,'tcp','example.com',65536)); assert(not "
           "pcall(giii.net.open,'tcp','x\\0y',443)); assert(not pcall(giii.ble.scan,false,65536)); "
           "assert(not pcall(giii.net.send,sock,string.rep('x',4097)))");
    uint16_t sock = 0;
    lua_getglobal(a, "sock");
    sock = (uint16_t)lua_tointeger(a, -1);
    lua_pop(a, 1);
    lua_pushinteger(b, sock);
    lua_setglobal(b, "other");
    script(b, "local n,e=giii.net.send(other,'x'); assert(n==nil and e<0)");
    CHECK(giii_sup_revoke(&sup, owner_a, GIII_PERM_NETWORK) == GIII_OK);
    CHECK(closed == 1);
    script(a, "local h,e=giii.net.open('tcp','example.com',443); assert(h==nil and e<0)");
    lua_close(a);
    lua_close(b);
}
static void test_event_copy_stale_revoke_overflow(void)
{
    setup();
    uint8_t payload[] = {1, 2, 3};
    giii_ble_event_t ev = {.type = GIII_BLE_EV_GATTC, .req = 7, .data = payload, .len = 3};
    giii_net_app_ble_event(&facade, owner_a, &ev);
    payload[0] = 99;
    giii_net_app_event_t out;
    CHECK(giii_net_app_poll(&facade, owner_b, &out) == GIII_ERR_AGAIN);
    CHECK(giii_net_app_poll(&facade, owner_a, &out) == GIII_OK);
    CHECK(out.data[0] == 1 && out.req == 7);
    for (int i = 0; i < GIII_NET_APP_EVENTS + 1; i++)
        giii_net_app_ble_event(&facade, owner_a, &ev);
    CHECK(giii_net_app_poll(&facade, owner_a, &out) == GIII_OK);
    CHECK(out.source == 0 && out.err == GIII_ERR_NO_MEM && out.value == 1);
    CHECK(giii_sup_revoke(&sup, owner_a, GIII_PERM_BLUETOOTH) == GIII_OK);
    lua_State *denied = state(owner_a);
    script(denied, "local ok,e=giii.ble.apply(); assert(ok==nil and e<0)");
    lua_close(denied);
    CHECK(giii_net_app_poll(&facade, owner_a, &out) == GIII_ERR_AGAIN);
    giii_net_app_ble_event(&facade, owner_a, &ev);
    CHECK(giii_net_app_poll(&facade, owner_a, &out) == GIII_ERR_AGAIN);
    CHECK(giii_sup_grant(&sup, owner_a, GIII_PERM_BLUETOOTH) == GIII_OK);
    uint16_t scan_h;
    CHECK(giii_ble_scan_start(&ble, owner_a, NULL, &scan_h) == GIII_OK);
    giii_ble_adv_report_t report = {.len = 3, .data = {2, 1, 6}};
    ev = (giii_ble_event_t){.type = GIII_BLE_EV_ADV, .handle = scan_h, .adv = &report};
    giii_net_app_ble_event(&facade, owner_a, &ev);
    CHECK(giii_ble_scan_stop(&ble, owner_a, scan_h) == GIII_OK);
    CHECK(giii_net_app_poll(&facade, owner_a, &out) == GIII_ERR_AGAIN);
    ble.conns[0] = (giii_ble_conn_t){.used = true, .owner = owner_a, .be_conn = 42};
    ev = (giii_ble_event_t){.type = GIII_BLE_EV_NOTIFIED, .conn = 42, .data = payload, .len = 3};
    giii_net_app_ble_event(&facade, owner_a, &ev);
    ble.conns[0].used = false;
    CHECK(giii_net_app_poll(&facade, owner_a, &out) == GIII_ERR_AGAIN);
    ble.conns[0] = (giii_ble_conn_t){.used = true, .owner = owner_a, .be_conn = 42};
    giii_net_app_ble_event(&facade, owner_a, &ev);
    giii_ble_event_t disconnected = {.type = GIII_BLE_EV_DISCONNECTED, .conn = 42};
    giii_net_app_ble_event(&facade, owner_a, &disconnected);
    /* The same backend connection ID is reused before the app polls. */
    ble.conns[0] = (giii_ble_conn_t){.used = true, .owner = owner_a, .be_conn = 42};
    CHECK(giii_net_app_poll(&facade, owner_a, &out) == GIII_OK);
    CHECK(out.type == GIII_BLE_EV_DISCONNECTED);
    CHECK(giii_net_app_poll(&facade, owner_a, &out) == GIII_ERR_AGAIN);
    giii_net_app_owner_exit(&facade, owner_a);
    CHECK(giii_net_app_poll(&facade, owner_a, &out) == GIII_ERR_AGAIN);
}
static void test_peer_rollback_and_lua(void)
{
    setup();
    lua_State *a = state(owner_a), *b = state(owner_b);
    script(a, "uuid=string.rep('a',16); s,ad,sc=giii.peer.open(uuid,'Gizmo','hello'); assert(s and "
              "ad and sc); assert(giii.peer.maturity=='Experimental')");
    script(b,
           "local s,e=giii.peer.open(string.rep('b',16),'Gizmo','hello'); assert(s==nil and e<0)");
    int services = 0, scans = 0;
    for (int i = 0; i < GIII_BLE_MAX_SERVICES; i++)
        services += ble.svcs[i].used;
    for (int i = 0; i < GIII_BLE_MAX_SCANS; i++)
        scans += ble.scans[i].used;
    CHECK(services == 1 && scans == 1);
    script(a, "assert(giii.peer.close(s,ad,sc)==0)");
    for (int i = 0; i < GIII_BLE_MAX_SERVICES; i++)
        CHECK(!ble.svcs[i].used);
    for (int i = 0; i < GIII_BLE_MAX_SCANS; i++)
        CHECK(!ble.scans[i].used);
    lua_close(a);
    lua_close(b);
}
static void test_wasm_import_execution(void)
{
    static giii_wasm_runtime_t runtime;
    static giii_wasm_host_t host;
    static uint8_t image[2048];
    char path[512];
    snprintf(path, sizeof(path), "%s/wasm/network.wasm", GIII_FIXTURES);
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    if (f == NULL)
        return;
    size_t n = fread(image, 1, sizeof(image), f);
    fclose(f);
    CHECK(n > 0);
    for (int which = 1; which <= 6; which++) {
        setup();
        host.network = &facade;
        CHECK(giii_wasm_runtime_init(&runtime, &sup, &host) == GIII_OK);
        CHECK(giii_sup_add_runtime(&sup, &runtime.runtime) == GIII_OK);
        giii_app_desc_t d = {.id = "dev.net.wasm",
                             .sdk_min = GIII_SDK_VERSION,
                             .runtime = "wasm",
                             .permissions = GIII_PERM_NETWORK,
                             .mem_request = 512u << 10,
                             .mem_min = 512u << 10,
                             .image = image,
                             .image_size = n};
        giii_owner_t id;
        char why[160];
        giii_err_t err = giii_sup_launch(&sup, &d, true, &id, why, sizeof(why));
        if (err != GIII_OK)
            fprintf(stderr, "WASM network launch: %s\n", why);
        CHECK(err == GIII_OK);
        if (err != GIII_OK)
            continue;
        CHECK(giii_sup_grant(&sup, id, GIII_PERM_NETWORK) == GIII_OK);
        for (int i = 0; i < 3; i++)
            giii_sup_tick(&sup);
        giii_event_t ev = {.type = GIII_EVT_USER, .a = which};
        CHECK(giii_sup_post(&sup, id, &ev) == GIII_OK);
        for (int i = 0; i < 3; i++)
            giii_sup_tick(&sup);
        giii_app_instance_t *inst = giii_sup_app(&sup, id);
        CHECK(inst != NULL);
        if (inst != NULL)
            CHECK((inst->state == GIII_APP_FAILED) == (which == 2 || which == 5));
        if (which == 1)
            CHECK(giii_net_capacity(&net, id) == 0);
        giii_sup_stop(&sup, id, GIII_ERR_CANCELLED);
        for (int i = 0; i < 3; i++)
            giii_sup_tick(&sup);
        if (which == 1)
            CHECK(closed == 1);
    }
}
int main(void)
{
    RUN(test_lua_permissions_quota_validation);
    RUN(test_event_copy_stale_revoke_overflow);
    RUN(test_peer_rollback_and_lua);
    RUN(test_wasm_import_execution);
    TEST_EXIT();
}
