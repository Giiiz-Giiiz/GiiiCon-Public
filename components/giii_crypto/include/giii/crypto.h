/*
 * Hashing and signature verification used by packages, the official index and
 * OS images: SHA-256 (FIPS 180-4) and Ed25519 (RFC 8032, via vendored
 * Monocypher). Same code on the device and in host tests.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_SHA256_LEN 32
#define GIII_ED25519_PUB_LEN 32
#define GIII_ED25519_SIG_LEN 64

typedef struct {
    uint32_t h[8];
    uint64_t bytes;
    uint8_t buf[64];
    size_t used;
} giii_sha256_t;

void giii_sha256_init(giii_sha256_t *c);
void giii_sha256_update(giii_sha256_t *c, const void *data, size_t len);
void giii_sha256_final(giii_sha256_t *c, uint8_t out[GIII_SHA256_LEN]);
void giii_sha256(const void *data, size_t len, uint8_t out[GIII_SHA256_LEN]);

bool giii_ed25519_verify(const uint8_t sig[GIII_ED25519_SIG_LEN],
                         const uint8_t pub[GIII_ED25519_PUB_LEN], const void *msg, size_t len);

/* Lowercase hex; `out` must hold 2 * len + 1 bytes. */
void giii_hex(const uint8_t *bytes, size_t len, char *out);
/* Constant-time comparison. */
bool giii_ct_equal(const void *a, const void *b, size_t len);

#ifdef __cplusplus
}
#endif
