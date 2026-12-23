/* Index fetcher over a giii_fs_t (host tests, the simulator, a site copied to SD). */
#pragma once

#include "giii/index/index.h"

typedef struct {
    const giii_fs_t *fs;
    const char *root;    /* site directory on fs, e.g. "/site" */
    uint32_t fail_after; /* test hook: fail with GIII_ERR_IO after this many bytes (0 = never) */
} giii_idx_fs_site_t;

giii_err_t giii_idx_fs_get(void *ctx, const char *name, uint64_t offset, uint32_t max_total,
                           giii_idx_sink_fn sink, void *sink_ctx);
