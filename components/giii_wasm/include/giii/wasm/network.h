#pragma once
#include "giii/net/app.h"
#include "wasm_export.h"
/* Runtime-private bridges; pointers always pass WAMR linear-memory validation. */
giii_net_app_t *giii_wasm_network_context(wasm_exec_env_t env, giii_owner_t *owner);
void *giii_wasm_network_guest(wasm_exec_env_t env, uint32_t off, uint32_t len);
/* Event wire format: 32-byte little-endian header, then data (max 512).
 * u8 source,type,chr,has_adv; u16 handle,conn,req,len; i32 value,error;
 * u8 address[6],address_type,rssi,adv_len,connectable,scan_rsp,reserved;
 * then data, followed by adv_len advertising bytes (max 31).
 * net_poll(ptr,cap) returns total bytes or AGAIN. cap must be >=575.
 * GATT service wire: 18-byte UUID {u8 is16,reserved,u8 uuid[16]} (uuid16 LE
 * in first 2 UUID bytes), u8 characteristic count; each characteristic is
 * UUID(18), properties(1), max_length LE(2). No host padding is exposed. */
int32_t giii_wasm_net_open(wasm_exec_env_t e, int32_t kind, uint32_t ptr, uint32_t len,
                           int32_t port, int32_t timeout);
int32_t giii_wasm_net_send(wasm_exec_env_t e, int32_t h, uint32_t ptr, uint32_t len);
int32_t giii_wasm_net_recv(wasm_exec_env_t e, int32_t h, uint32_t ptr, uint32_t len);
int32_t giii_wasm_net_close(wasm_exec_env_t e, int32_t h);
int32_t giii_wasm_net_poll(wasm_exec_env_t e, uint32_t ptr, uint32_t cap);
int32_t giii_wasm_ble_scan(wasm_exec_env_t e, int32_t active, int32_t uuid);
int32_t giii_wasm_ble_scan_stop(wasm_exec_env_t e, int32_t h);
int32_t giii_wasm_ble_adv(wasm_exec_env_t e, uint32_t ptr, uint32_t len, uint32_t rsp,
                          uint32_t rlen, int32_t interval, int32_t connectable);
int32_t giii_wasm_ble_adv_stop(wasm_exec_env_t e, int32_t h);
int32_t giii_wasm_ble_connect(wasm_exec_env_t e, uint32_t ptr, int32_t type);
int32_t giii_wasm_ble_disconnect(wasm_exec_env_t e, int32_t h);
int32_t giii_wasm_ble_service(wasm_exec_env_t e, uint32_t ptr, uint32_t len);
int32_t giii_wasm_ble_service_remove(wasm_exec_env_t e, int32_t h);
int32_t giii_wasm_ble_apply(wasm_exec_env_t e);
int32_t giii_wasm_ble_value(wasm_exec_env_t e, int32_t svc, int32_t chr, uint32_t ptr,
                            uint32_t len);
int32_t giii_wasm_ble_notify(wasm_exec_env_t e, int32_t svc, int32_t chr, int32_t conn,
                             uint32_t ptr, uint32_t len);
int32_t giii_wasm_ble_request(wasm_exec_env_t e, int32_t op, int32_t conn, int32_t attr,
                              uint32_t ptr, uint32_t len);
#define GIII_WASM_NETWORK_NATIVES                                                                  \
    {"net_open", (void *)giii_wasm_net_open, "(iiiii)i", NULL},                                    \
        {"net_send", (void *)giii_wasm_net_send, "(iii)i", NULL},                                  \
        {"net_recv", (void *)giii_wasm_net_recv, "(iii)i", NULL},                                  \
        {"net_close", (void *)giii_wasm_net_close, "(i)i", NULL},                                  \
        {"net_poll", (void *)giii_wasm_net_poll, "(ii)i", NULL},                                   \
        {"ble_scan", (void *)giii_wasm_ble_scan, "(ii)i", NULL},                                   \
        {"ble_scan_stop", (void *)giii_wasm_ble_scan_stop, "(i)i", NULL},                          \
        {"ble_advertise", (void *)giii_wasm_ble_adv, "(iiiiii)i", NULL},                           \
        {"ble_advertise_stop", (void *)giii_wasm_ble_adv_stop, "(i)i", NULL},                      \
        {"ble_connect", (void *)giii_wasm_ble_connect, "(ii)i", NULL},                             \
        {"ble_disconnect", (void *)giii_wasm_ble_disconnect, "(i)i", NULL},                        \
        {"ble_service", (void *)giii_wasm_ble_service, "(ii)i", NULL},                             \
        {"ble_service_remove", (void *)giii_wasm_ble_service_remove, "(i)i", NULL},                \
        {"ble_apply", (void *)giii_wasm_ble_apply, "()i", NULL},                                   \
        {"ble_set_value", (void *)giii_wasm_ble_value, "(iiii)i", NULL},                           \
        {"ble_notify", (void *)giii_wasm_ble_notify, "(iiiii)i", NULL},                            \
        {"ble_request", (void *)giii_wasm_ble_request, "(iiiii)i", NULL},
