/*
 * GPK1 package container (ADR-004): bounded parsing, signature verification
 * and streamed extraction with per-entry SHA-256 checks.
 */
#pragma once

#include "giii/crypto.h"
#include "giii/storage/fs.h"
#include "giii/storage/path.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_PKG_MAX_MANIFEST (16u * 1024u)
#define GIII_PKG_MAX_ENTRIES 1024u
#define GIII_PKG_MAX_INDEX (64u * 1024u)
#define GIII_PKG_HEADER_SIZE 32u
#define GIII_PKG_SIG_SIZE 104u
#define GIII_PKG_KEY_ID_MAX 48

typedef struct {
    char path[GIII_REL_PATH_MAX + 1];
    uint32_t offset;
    uint32_t size;
    uint8_t sha256[GIII_SHA256_LEN];
} giii_pkg_entry_t;

typedef struct {
    uint8_t header[GIII_PKG_HEADER_SIZE];
    uint32_t manifest_len;
    uint32_t entry_count;
    uint32_t index_len;
    uint32_t payload_len;
    uint64_t payload_offset;
    char *manifest; /* NUL-terminated copy, owned */
    uint8_t *index; /* owned */
    bool is_signed;
    uint8_t pubkey[GIII_ED25519_PUB_LEN];
    char key_id[GIII_PKG_KEY_ID_MAX + 1]; /* "ed25519:<32 hex>" or "" when unsigned */
    uint8_t archive_sha256[GIII_SHA256_LEN];
} giii_pkg_t;

/*
 * Reads and verifies the container structure, every index entry, the archive
 * hash and (if present) the signature. Payload hashes are checked during
 * extraction (and by giii_pkg_verify_payload).
 */
giii_err_t giii_pkg_open(giii_pkg_t *p, const giii_fs_t *fs, const char *path, char *why,
                         size_t why_len);
void giii_pkg_close(giii_pkg_t *p);
giii_err_t giii_pkg_entry(const giii_pkg_t *p, uint32_t i, giii_pkg_entry_t *out);
/* Streams every payload to dest_dir/<path>, verifying sizes and SHA-256. */
giii_err_t giii_pkg_extract(const giii_pkg_t *p, const giii_fs_t *fs, const char *archive,
                            const char *dest_dir, char *why, size_t why_len);
/* Re-hashes installed files against the index (SD can be modified outside the device). */
giii_err_t giii_pkg_verify_tree(const giii_pkg_t *p, const giii_fs_t *fs, const char *dir,
                                char *why, size_t why_len);
/* Writes the header+manifest+index ("seal") so an installed tree can be re-verified later. */
giii_err_t giii_pkg_write_seal(const giii_pkg_t *p, const giii_fs_t *fs, const char *path);
giii_err_t giii_pkg_open_seal(giii_pkg_t *p, const giii_fs_t *fs, const char *path, char *why,
                              size_t why_len);

/* SHA-256 over header+manifest+index: what is signed, and what the package DB pins. */
void giii_pkg_meta_digest(const giii_pkg_t *p, uint8_t out[GIII_SHA256_LEN]);
void giii_pkg_key_id(const uint8_t pub[GIII_ED25519_PUB_LEN], char out[GIII_PKG_KEY_ID_MAX + 1]);

#ifdef __cplusplus
}
#endif
