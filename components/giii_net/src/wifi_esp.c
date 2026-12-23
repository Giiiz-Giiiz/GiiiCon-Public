#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "giii/net/esp.h"
#include "mbedtls/platform_util.h"

typedef struct {
    uint8_t kind; /* 1 scan done, 2 associated, 3 got ip, 4 disconnected */
    uint8_t reason;
    uint32_t ip;
} wifi_msg_t;

static QueueHandle_t s_q;
static bool s_started;
static bool s_scan_inflight;    /* OS task only: consumed completion before another scan */
static atomic_bool s_scan_lost; /* event queue overflow must not wedge future scans */
/* Scan records exceed 2 KiB: too big for the OS task's stack, and only needed while a scan
 * completes, so they live on the heap (PSRAM preferred) for that moment. */
typedef struct {
    wifi_ap_record_t records[GIII_WIFI_MAX_SCAN];
    giii_wifi_ap_t aps[GIII_WIFI_MAX_SCAN];
} scan_buf_t;

static uint8_t map_reason(uint8_t r)
{
    switch (r) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
        return GIII_WIFI_AUTH_FAILED;
    case WIFI_REASON_NO_AP_FOUND:
        return GIII_WIFI_NOT_FOUND;
    case WIFI_REASON_ASSOC_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_BEACON_TIMEOUT:
        return GIII_WIFI_ASSOC_TIMEOUT;
    default:
        return GIII_WIFI_LOST;
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    wifi_msg_t m = {0};
    if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        m.kind = 1;
        m.reason = ((wifi_event_sta_scan_done_t *)data)->status != 0;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        m.kind = 2;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        m.kind = 4;
        m.reason = map_reason(((wifi_event_sta_disconnected_t *)data)->reason);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        m.kind = 3;
        m.ip = ((ip_event_got_ip_t *)data)->ip_info.ip.addr;
    } else {
        return;
    }
    if (xQueueSend(s_q, &m, 0) != pdTRUE && m.kind == 1)
        atomic_store(&s_scan_lost, true);
}

static giii_err_t be_radio(void *ctx, bool on)
{
    (void)ctx;
    if (on && !s_started) {
        if (esp_wifi_start() != ESP_OK) {
            return GIII_ERR_UNAVAILABLE;
        }
        s_started = true;
    } else if (!on && s_started) {
        (void)esp_wifi_scan_stop();
        (void)esp_wifi_clear_ap_list();
        (void)esp_wifi_stop();
        s_started = false;
    }
    return GIII_OK;
}

static giii_err_t be_scan(void *ctx)
{
    (void)ctx;
    /* Even after a manager timeout/cancel, drain the old completion first;
     * otherwise it could be mistaken for a new Settings scan. */
    if (s_scan_inflight)
        return GIII_ERR_BUSY;
    esp_err_t err = esp_wifi_scan_start(NULL, false);
    if (err == ESP_OK) {
        s_scan_inflight = true;
        return GIII_OK;
    }
    if (err == ESP_ERR_WIFI_STATE)
        return GIII_ERR_BUSY;
    return GIII_ERR_UNAVAILABLE;
}

static giii_err_t be_connect(void *ctx, const char *ssid, const char *pass)
{
    (void)ctx;
    wifi_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    /* both fields may be completely full (no terminator), as the Wi-Fi driver allows */
    memcpy(cfg.sta.ssid, ssid, strnlen(ssid, sizeof(cfg.sta.ssid)));
    memcpy(cfg.sta.password, pass, strnlen(pass, sizeof(cfg.sta.password)));
    cfg.sta.threshold.authmode = pass[0] != '\0' ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;
    esp_err_t set = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    mbedtls_platform_zeroize(&cfg, sizeof(cfg)); /* the driver keeps its own copy */
    if (set != ESP_OK) {
        return GIII_ERR_INVALID_ARG;
    }
    return esp_wifi_connect() == ESP_OK ? GIII_OK : GIII_ERR_BUSY;
}

static giii_err_t be_disconnect(void *ctx)
{
    (void)ctx;
    (void)esp_wifi_disconnect();
    return GIII_OK;
}

static giii_err_t be_power_save(void *ctx, uint8_t mode)
{
    (void)ctx;
    wifi_ps_type_t ps = mode == GIII_WIFI_PS_NONE  ? WIFI_PS_NONE
                        : mode == GIII_WIFI_PS_MAX ? WIFI_PS_MAX_MODEM
                                                   : WIFI_PS_MIN_MODEM;
    return esp_wifi_set_ps(ps) == ESP_OK ? GIII_OK : GIII_ERR_UNAVAILABLE;
}

giii_err_t giii_wifi_esp_backend(giii_wifi_backend_t *out)
{
    s_q = xQueueCreate(16, sizeof(wifi_msg_t));
    if (s_q == NULL || esp_netif_init() != ESP_OK) {
        return GIII_ERR_NO_MEM;
    }
    esp_err_t e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        return GIII_ERR_UNAVAILABLE;
    }
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&cfg) != ESP_OK || esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
        esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK /* credentials stay in the OS save */) {
        return GIII_ERR_UNAVAILABLE;
    }
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    *out = (giii_wifi_backend_t){.radio = be_radio,
                                 .scan = be_scan,
                                 .connect = be_connect,
                                 .disconnect = be_disconnect,
                                 .power_save = be_power_save};
    return GIII_OK;
}

void giii_wifi_esp_poll(giii_wifi_t *w, int64_t now)
{
    if (atomic_exchange(&s_scan_lost, false)) {
        s_scan_inflight = false;
        (void)esp_wifi_clear_ap_list();
        giii_wifi_scan_failed(w, GIII_ERR_OVERFLOW, now);
    }
    wifi_msg_t m;
    while (s_q != NULL && xQueueReceive(s_q, &m, 0) == pdTRUE) {
        switch (m.kind) {
        case 1: {
            s_scan_inflight = false;
            uint16_t n = GIII_WIFI_MAX_SCAN;
            scan_buf_t *b =
                heap_caps_calloc_prefer(1, sizeof(*b), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
            if (b == NULL || m.reason != 0 ||
                esp_wifi_scan_get_ap_records(&n, b->records) != ESP_OK) {
                (void)esp_wifi_clear_ap_list();
                giii_wifi_scan_failed(w, b == NULL ? GIII_ERR_NO_MEM : GIII_ERR_IO, now);
                free(b);
                break;
            }
            if (n > GIII_WIFI_MAX_SCAN)
                n = GIII_WIFI_MAX_SCAN;
            for (uint16_t i = 0; i < n; i++) {
                memcpy(b->aps[i].ssid, b->records[i].ssid, 32);
                b->aps[i].rssi = b->records[i].rssi;
                b->aps[i].open = b->records[i].authmode == WIFI_AUTH_OPEN;
            }
            giii_wifi_scan_done(w, b->aps, n, now);
            free(b);
            break;
        }
        case 2:
            giii_wifi_associated(w, now);
            break;
        case 3:
            giii_wifi_got_ip(w, m.ip, now);
            break;
        default:
            giii_wifi_disconnected(w, m.reason, now);
            break;
        }
    }
    giii_wifi_tick(w, now);
}
