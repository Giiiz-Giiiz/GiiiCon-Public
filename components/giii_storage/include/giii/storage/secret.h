/* OS-only encrypted records. Never register these operations in app service tables.
 * Keys and nonces come from trusted device providers, never a repository seed.
 * Use a dedicated root outside /data so ordinary app backups cannot contain secrets. */
#pragma once

#include "giii/storage/save.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_SECRET_MAX 4096

typedef struct {
    void *ctx;
    giii_err_t (*key)(void *ctx, uint8_t out[32]);
    giii_err_t (*random)(void *ctx, void *out, size_t len);
} giii_secret_provider_t;

giii_err_t giii_secret_write(giii_saves_t *saves, const giii_secret_provider_t *provider,
                             const char *slot, const void *plain, size_t len);
/* On every error clears the caller's buffer and sets len to zero. */
giii_err_t giii_secret_read(giii_saves_t *saves, const giii_secret_provider_t *provider,
                            const char *slot, void *plain, size_t cap, size_t *len);

#ifdef __cplusplus
}
#endif
