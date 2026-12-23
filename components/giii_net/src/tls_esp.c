/* ESP-TLS handshake/DNS run on bounded worker tasks, never the OS task.
 * The OS owns connected TLS objects; generation rejects late worker results. */
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "giii/net/esp.h"
#include <stdlib.h>
#include <string.h>

#define TLS_SLOTS 2
#define TLS_ID_BASE 10
#define TLS_RX 1024
static giii_sock_backend_t raw;
static SemaphoreHandle_t lock;
typedef struct {
    bool used, pending, closed;
    uint32_t gen;
    esp_tls_t *tls;
    giii_err_t err;
    size_t len, pos;
    uint8_t rx[TLS_RX], tx[TLS_RX];
    size_t tx_len, tx_pos;
} tls_slot_t;
static tls_slot_t *slots; /* heap (PSRAM preferred): only once the network starts */
typedef struct {
    int id;
    uint32_t gen;
    uint16_t port;
    char host[254];
} work_t;

static void handshake(void *arg)
{
    work_t *w = arg;
    esp_tls_t *tls = esp_tls_init();
    esp_tls_cfg_t cfg = {
        .non_block = true, .timeout_ms = 15000, .crt_bundle_attach = esp_crt_bundle_attach};
    int r = tls ? 0 : -1;
    int64_t deadline = esp_timer_get_time() + 15000000;
    while (tls && r == 0 && esp_timer_get_time() < deadline) {
        xSemaphoreTake(lock, portMAX_DELAY);
        bool active = slots[w->id].used && slots[w->id].gen == w->gen;
        xSemaphoreGive(lock);
        if (!active) {
            r = -1;
            break;
        }
        r = esp_tls_conn_new_async(w->host, (int)strlen(w->host), w->port, &cfg, tls);
        if (r == 0)
            vTaskDelay(pdMS_TO_TICKS(10));
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    tls_slot_t *s = &slots[w->id];
    s->pending = false;
    if (s->used && s->gen == w->gen) {
        if (r == 1) {
            s->tls = tls;
            tls = NULL;
        } else
            s->err = r == 0 ? GIII_ERR_TIMEOUT : GIII_ERR_IO;
    }
    xSemaphoreGive(lock);
    if (tls)
        esp_tls_conn_destroy(tls);
    free(w);
    vTaskDelete(NULL);
}
static int open_tls(void *ctx, uint8_t kind, const char *host, uint16_t port)
{
    (void)ctx;
    if (kind != GIII_SOCK_TLS)
        return raw.open(raw.ctx, kind, host, port);
    work_t *w = calloc(1, sizeof(*w));
    if (!w)
        return GIII_ERR_NO_MEM;
    xSemaphoreTake(lock, portMAX_DELAY);
    int id;
    for (id = 0; id < TLS_SLOTS && (slots[id].used || slots[id].pending); id++) {
    }
    if (id == TLS_SLOTS) {
        xSemaphoreGive(lock);
        free(w);
        return GIII_ERR_QUOTA;
    }
    tls_slot_t *s = &slots[id];
    uint32_t gen = s->gen + 1;
    memset(s, 0, sizeof(*s));
    s->gen = gen;
    s->used = s->pending = true;
    w->id = id;
    w->gen = gen;
    w->port = port;
    strncpy(w->host, host, sizeof(w->host) - 1);
    xSemaphoreGive(lock);
    if (xTaskCreate(handshake, "giii.tls", 6144, w, tskIDLE_PRIORITY + 2, NULL) != pdPASS) {
        xSemaphoreTake(lock, portMAX_DELAY);
        s->used = s->pending = false;
        xSemaphoreGive(lock);
        free(w);
        return GIII_ERR_NO_MEM;
    }
    return TLS_ID_BASE + id;
}
static bool again(int r)
{
    return r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE;
}
static uint8_t poll_tls(void *ctx, int id, uint32_t *readable, uint32_t *writable, giii_err_t *err)
{
    (void)ctx;
    if (id < TLS_ID_BASE)
        return raw.poll(raw.ctx, id, readable, writable, err);
    tls_slot_t *s = &slots[id - TLS_ID_BASE];
    *readable = *writable = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (s->err) {
        *err = s->err;
        xSemaphoreGive(lock);
        return GIII_SOCK_ST_ERROR;
    }
    if (!s->tls) {
        xSemaphoreGive(lock);
        return 0;
    }
    if (s->tx_pos < s->tx_len && !s->closed) {
        int r = esp_tls_conn_write(s->tls, s->tx + s->tx_pos, s->tx_len - s->tx_pos);
        if (r > 0)
            s->tx_pos += (size_t)r;
        else if (!again(r)) {
            s->err = *err = GIII_ERR_IO;
            xSemaphoreGive(lock);
            return GIII_SOCK_ST_ERROR;
        }
        if (s->tx_pos == s->tx_len)
            s->tx_len = s->tx_pos = 0;
    }
    if (s->pos == s->len && !s->closed) {
        int r = esp_tls_conn_read(s->tls, s->rx, sizeof(s->rx));
        if (r > 0) {
            s->pos = 0;
            s->len = (size_t)r;
        } else if (r == 0)
            s->closed = true;
        else if (!again(r)) {
            s->err = *err = GIII_ERR_IO;
            xSemaphoreGive(lock);
            return GIII_SOCK_ST_ERROR;
        }
    }
    *readable = (uint32_t)(s->len - s->pos);
    *writable = s->closed || s->tx_len ? 0 : TLS_RX;
    uint8_t st = (uint8_t)(GIII_SOCK_ST_CONNECTED | (s->closed ? GIII_SOCK_ST_CLOSED : 0));
    xSemaphoreGive(lock);
    return st;
}
static int32_t send_tls(void *ctx, int id, const void *data, size_t len)
{
    (void)ctx;
    if (id < TLS_ID_BASE)
        return raw.send(raw.ctx, id, data, len);
    tls_slot_t *s = &slots[id - TLS_ID_BASE];
    xSemaphoreTake(lock, portMAX_DELAY);
    if (!s->tls || s->closed) {
        xSemaphoreGive(lock);
        return GIII_ERR_AGAIN;
    }
    if (s->tx_len) {
        xSemaphoreGive(lock);
        return 0;
    }
    if (len > TLS_RX)
        len = TLS_RX;
    if (len)
        memcpy(s->tx, data, len);
    s->tx_len = len;
    s->tx_pos = 0;
    xSemaphoreGive(lock);
    return (int32_t)len;
}
static int32_t recv_tls(void *ctx, int id, void *out, size_t cap)
{
    (void)ctx;
    if (id < TLS_ID_BASE)
        return raw.recv(raw.ctx, id, out, cap);
    tls_slot_t *s = &slots[id - TLS_ID_BASE];
    size_t n = s->len - s->pos;
    if (n > cap)
        n = cap;
    if (n)
        memcpy(out, s->rx + s->pos, n);
    s->pos += n;
    return (int32_t)n;
}
static void close_tls(void *ctx, int id)
{
    (void)ctx;
    if (id < TLS_ID_BASE) {
        raw.close(raw.ctx, id);
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    tls_slot_t *s = &slots[id - TLS_ID_BASE];
    esp_tls_t *tls = s->tls;
    s->tls = NULL;
    s->used = false;
    s->gen++;
    /* Keep pending until the DNS/handshake worker finishes; no unbounded workers. */
    xSemaphoreGive(lock);
    if (tls)
        esp_tls_conn_destroy(tls);
}
giii_err_t giii_sock_tls_esp_backend(giii_sock_backend_t *out)
{
    if (!out)
        return GIII_ERR_INVALID_ARG;
    if (!lock) {
        if (!slots)
            slots = heap_caps_calloc_prefer(TLS_SLOTS, sizeof(*slots), 2, MALLOC_CAP_SPIRAM,
                                            MALLOC_CAP_INTERNAL);
        if (!slots)
            return GIII_ERR_NO_MEM;
        lock = xSemaphoreCreateMutex();
        if (!lock)
            return GIII_ERR_NO_MEM;
        giii_err_t err = giii_sock_esp_backend(&raw);
        if (err != GIII_OK) {
            vSemaphoreDelete(lock);
            lock = NULL;
            return err;
        }
    }
    *out = (giii_sock_backend_t){.open = open_tls,
                                 .poll = poll_tls,
                                 .send = send_tls,
                                 .recv = recv_tls,
                                 .close = close_tls,
                                 .max_sockets = 10,
                                 .tls = true};
    return GIII_OK;
}
