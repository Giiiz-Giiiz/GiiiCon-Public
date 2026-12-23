/*
 * ESP-IDF backends (device only): Wi-Fi station and lwIP sockets.
 * Neither is verified on hardware yet. Stack events are queued from the
 * ESP event task and applied on the OS task by the poll functions, so the
 * managers stay single-threaded.
 */
#pragma once

#include "giii/net/ble.h"
#include "giii/net/net.h"
#include "giii/net/wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

giii_err_t giii_wifi_esp_backend(giii_wifi_backend_t *out);
/* Applies queued Wi-Fi / IP events to the manager. Call from the OS task. */
void giii_wifi_esp_poll(giii_wifi_t *w, int64_t now_us);

/* Raw TCP / UDP with non-blocking sockets; names resolve on a resolver task.
 * Use giii_sock_tls_esp_backend for TLS-capable app sockets. */
giii_err_t giii_sock_esp_backend(giii_sock_backend_t *out);

/* NimBLE is owned once by the OS. Call before giii_ble_init; a second call is
 * BUSY. GAP operations return AGAIN until host sync; poll retries scan/table
 * intent. Persistent bonds use NimBLE's NVS store (never erased on failure).
 * All app delivery runs from poll, never from the NimBLE host task. */
giii_err_t giii_ble_esp_backend(giii_ble_backend_t *out, giii_ble_caps_t *caps);
void giii_ble_esp_poll(giii_ble_t *b);
/* TCP/UDP plus two bounded verified ESP-TLS sessions. DNS/handshake workers are asynchronous. */
giii_err_t giii_sock_tls_esp_backend(giii_sock_backend_t *out);

#ifdef __cplusplus
}
#endif
