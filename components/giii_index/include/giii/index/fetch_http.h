/*
 * Index fetcher over HTTP(S) with esp_http_client (device only, not verified on
 * hardware). Tries each base URL in turn; trust never depends on which one
 * answered: every byte is checked against signatures and pins.
 */
#pragma once

#include "giii/index/index.h"

typedef struct {
    const char *base[1 + GIII_IDX_MAX_MIRRORS]; /* "https://host/index/" */
    uint8_t nbase;
    uint32_t timeout_ms;
} giii_idx_http_t;

giii_err_t giii_idx_http_get(void *ctx, const char *name, uint64_t offset, uint32_t max_total,
                             giii_idx_sink_fn sink, void *sink_ctx);
