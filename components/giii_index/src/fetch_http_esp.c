#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "giii/index/fetch_http.h"

static const char *TAG = "giii.index";

static giii_err_t get_one(const char *base, const char *name, uint64_t offset, uint32_t max_total,
                          uint32_t timeout_ms, giii_idx_sink_fn sink, void *sink_ctx)
{
    char url[256];
    (void)snprintf(url, sizeof(url), "%s%s", base, name);
    esp_http_client_config_t cfg = {.url = url,
                                    .timeout_ms = (int)timeout_ms,
                                    .crt_bundle_attach = esp_crt_bundle_attach,
                                    .buffer_size = 2048,
                                    .keep_alive_enable = false};
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (h == NULL) {
        return GIII_ERR_NO_MEM;
    }
    if (offset > 0) {
        char range[40];
        (void)snprintf(range, sizeof(range), "bytes=%" PRIu64 "-", offset);
        (void)esp_http_client_set_header(h, "Range", range);
    }
    giii_err_t err = GIII_OK;
    if (esp_http_client_open(h, 0) != ESP_OK) {
        err = GIII_ERR_UNAVAILABLE;
    }
    int64_t clen = err == GIII_OK ? esp_http_client_fetch_headers(h) : -1;
    int status = err == GIII_OK ? esp_http_client_get_status_code(h) : 0;
    uint64_t skip = 0;
    if (err == GIII_OK) {
        if (status == 404 || status == 410) {
            err = GIII_ERR_NOT_FOUND;
        } else if (status == 200 && offset > 0) {
            skip = offset; /* the server ignored Range: discard what we already have */
        } else if (status != 200 && status != 206) {
            err = GIII_ERR_IO;
        }
    }
    if (err == GIII_OK && clen >= 0 && (uint64_t)clen > skip + max_total) {
        err = GIII_ERR_OVERFLOW; /* longer than its pin: do not even start */
    }
    char buf[1024];
    uint64_t got = 0;
    while (err == GIII_OK) {
        int n = esp_http_client_read(h, buf, sizeof(buf));
        if (n < 0) {
            err = GIII_ERR_IO;
            break;
        }
        if (n == 0) {
            if (!esp_http_client_is_complete_data_received(h)) {
                err = GIII_ERR_IO; /* connection dropped: the caller resumes */
            }
            break;
        }
        const char *p = buf;
        size_t len = (size_t)n;
        if (skip > 0) {
            size_t k = skip < len ? (size_t)skip : len;
            skip -= k;
            p += k;
            len -= k;
        }
        if (len == 0) {
            continue;
        }
        if (got + len > max_total) {
            err = GIII_ERR_OVERFLOW;
            break;
        }
        err = sink(sink_ctx, (const uint8_t *)p, len);
        got += len;
    }
    (void)esp_http_client_close(h);
    (void)esp_http_client_cleanup(h);
    return err;
}

giii_err_t giii_idx_http_get(void *ctx, const char *name, uint64_t offset, uint32_t max_total,
                             giii_idx_sink_fn sink, void *sink_ctx)
{
    giii_idx_http_t *c = ctx;
    giii_err_t err = GIII_ERR_UNAVAILABLE;
    int not_found = 0;
    for (uint8_t i = 0; i < c->nbase; i++) {
        err = get_one(c->base[i], name, offset, max_total, c->timeout_ms, sink, sink_ctx);
        if (err == GIII_OK || err == GIII_ERR_OVERFLOW || err == GIII_ERR_CANCELLED ||
            err == GIII_ERR_CORRUPT) {
            return err; /* sink decisions are final; a partial body was already consumed */
        }
        if (err == GIII_ERR_NOT_FOUND) {
            not_found++;
        }
        ESP_LOGW(TAG, "%s%s: %s", c->base[i], name, giii_err_name(err));
    }
    return not_found == c->nbase ? GIII_ERR_NOT_FOUND : err;
}
