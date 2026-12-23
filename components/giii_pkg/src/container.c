#include "giii/pkg/container.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char SIG_DOMAIN[] = "GIIICON-PKG-V1"; /* + NUL, 15 bytes */

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static giii_err_t why_err(giii_err_t err, char *why, size_t len, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static giii_err_t why_err(giii_err_t err, char *why, size_t len, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return err;
}

void giii_pkg_key_id(const uint8_t pub[GIII_ED25519_PUB_LEN], char out[GIII_PKG_KEY_ID_MAX + 1])
{
    uint8_t d[GIII_SHA256_LEN];
    giii_sha256(pub, GIII_ED25519_PUB_LEN, d);
    (void)snprintf(out, 9, "ed25519:");
    giii_hex(d, 16, out + 8);
}

/* Validates the index layout: paths, contiguity, uniqueness, totals. */
static giii_err_t check_index(const giii_pkg_t *p, char *why, size_t len)
{
    uint32_t pos = 0;
    uint64_t expect = 0;
    for (uint32_t i = 0; i < p->entry_count; i++) {
        if (pos + 2 > p->index_len) {
            return why_err(GIII_ERR_CORRUPT, why, len, "index truncated at entry %u", (unsigned)i);
        }
        uint16_t n = le16(p->index + pos);
        pos += 2;
        if (n == 0 || n > GIII_REL_PATH_MAX || pos + n + 40 > p->index_len) {
            return why_err(GIII_ERR_CORRUPT, why, len, "bad path length in entry %u", (unsigned)i);
        }
        char path[GIII_REL_PATH_MAX + 1];
        memcpy(path, p->index + pos, n);
        path[n] = '\0';
        pos += n;
        if (memchr(path, '\0', n) != NULL || giii_path_check_relative(path) != GIII_OK) {
            return why_err(GIII_ERR_CORRUPT, why, len, "invalid path in entry %u", (unsigned)i);
        }
        for (uint16_t k = 0; k < n; k++) {
            if (path[k] >= 'A' && path[k] <= 'Z') {
                return why_err(GIII_ERR_CORRUPT, why, len, "uppercase path %s", path);
            }
        }
        uint32_t off = le32(p->index + pos);
        uint32_t size = le32(p->index + pos + 4);
        pos += 40;
        if (off != expect) {
            return why_err(GIII_ERR_CORRUPT, why, len, "entry %s is not contiguous", path);
        }
        expect += size;
        /* Duplicate check against earlier entries (paths are already lowercase). */
        uint32_t q = 0;
        for (uint32_t k = 0; k < i; k++) {
            uint16_t m = le16(p->index + q);
            if (m == n && memcmp(p->index + q + 2, path, n) == 0) {
                return why_err(GIII_ERR_CORRUPT, why, len, "duplicate path %s", path);
            }
            q += 2u + m + 40u;
        }
    }
    if (pos != p->index_len || expect != p->payload_len) {
        return why_err(GIII_ERR_CORRUPT, why, len, "index does not describe the payload exactly");
    }
    return GIII_OK;
}

giii_err_t giii_pkg_entry(const giii_pkg_t *p, uint32_t i, giii_pkg_entry_t *out)
{
    if (i >= p->entry_count) {
        return GIII_ERR_NOT_FOUND;
    }
    uint32_t pos = 0;
    for (uint32_t k = 0; k < i; k++) {
        pos += 2u + le16(p->index + pos) + 40u;
    }
    uint16_t n = le16(p->index + pos);
    memcpy(out->path, p->index + pos + 2, n);
    out->path[n] = '\0';
    pos += 2u + n;
    out->offset = le32(p->index + pos);
    out->size = le32(p->index + pos + 4);
    memcpy(out->sha256, p->index + pos + 8, GIII_SHA256_LEN);
    return GIII_OK;
}

static giii_err_t read_exact(const giii_fs_t *fs, int fd, void *buf, size_t n)
{
    giii_err_t err = giii_fs_read_all(fs, fd, buf, n);
    return err == GIII_ERR_CORRUPT ? GIII_ERR_CORRUPT : err;
}

static giii_err_t parse_head(giii_pkg_t *p, const uint8_t *h, uint64_t file_size, bool seal,
                             char *why, size_t len)
{
    if (memcmp(h, "GPK1", 4) != 0) {
        return why_err(GIII_ERR_CORRUPT, why, len, "not a GiiiCon package");
    }
    if (le16(h + 4) != 1 || le16(h + 6) != 0) {
        return why_err(GIII_ERR_INCOMPATIBLE, why, len, "package format v%u is not supported",
                       (unsigned)le16(h + 4));
    }
    for (int i = 24; i < 32; i++) {
        if (h[i] != 0) {
            return why_err(GIII_ERR_CORRUPT, why, len, "reserved header bytes are not zero");
        }
    }
    memcpy(p->header, h, GIII_PKG_HEADER_SIZE);
    p->manifest_len = le32(h + 8);
    p->entry_count = le32(h + 12);
    p->index_len = le32(h + 16);
    p->payload_len = le32(h + 20);
    if (p->manifest_len == 0 || p->manifest_len > GIII_PKG_MAX_MANIFEST ||
        p->entry_count > GIII_PKG_MAX_ENTRIES || p->index_len > GIII_PKG_MAX_INDEX) {
        return why_err(GIII_ERR_OVERFLOW, why, len, "package exceeds container limits");
    }
    p->payload_offset = (uint64_t)GIII_PKG_HEADER_SIZE + p->manifest_len + p->index_len;
    uint64_t end = p->payload_offset + p->payload_len;
    if (seal) {
        if (file_size != p->payload_offset) {
            return why_err(GIII_ERR_CORRUPT, why, len, "seal size mismatch");
        }
    } else if (file_size != end && file_size != end + GIII_PKG_SIG_SIZE) {
        return why_err(GIII_ERR_CORRUPT, why, len, "file size does not match the header");
    }
    return GIII_OK;
}

static giii_err_t load_meta(giii_pkg_t *p, const giii_fs_t *fs, int fd, char *why, size_t len)
{
    p->manifest = malloc(p->manifest_len + 1u);
    p->index = malloc(p->index_len ? p->index_len : 1u);
    if (p->manifest == NULL || p->index == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = read_exact(fs, fd, p->manifest, p->manifest_len);
    if (err == GIII_OK) {
        err = read_exact(fs, fd, p->index, p->index_len);
    }
    if (err != GIII_OK) {
        return why_err(err, why, len, "cannot read manifest/index");
    }
    p->manifest[p->manifest_len] = '\0';
    if (memchr(p->manifest, '\0', p->manifest_len) != NULL) {
        return why_err(GIII_ERR_CORRUPT, why, len, "manifest contains NUL bytes");
    }
    return check_index(p, why, len);
}

void giii_pkg_meta_digest(const giii_pkg_t *p, uint8_t out[GIII_SHA256_LEN])
{
    giii_sha256_t c;
    giii_sha256_init(&c);
    giii_sha256_update(&c, p->header, GIII_PKG_HEADER_SIZE);
    giii_sha256_update(&c, p->manifest, p->manifest_len);
    giii_sha256_update(&c, p->index, p->index_len);
    giii_sha256_final(&c, out);
}

giii_err_t giii_pkg_open(giii_pkg_t *p, const giii_fs_t *fs, const char *path, char *why,
                         size_t why_len)
{
    memset(p, 0, sizeof(*p));
    giii_fs_stat_t st;
    giii_err_t err = fs->stat(fs->ctx, path, &st);
    if (err != GIII_OK) {
        return why_err(err, why, why_len, "cannot open %s", path);
    }
    if (st.is_dir || st.size < GIII_PKG_HEADER_SIZE || st.size > 0xffffffffu) {
        return why_err(GIII_ERR_CORRUPT, why, why_len, "not a package file");
    }
    int fd = fs->open(fs->ctx, path, GIII_FS_READ);
    if (fd < 0) {
        return why_err((giii_err_t)fd, why, why_len, "cannot open %s", path);
    }
    uint8_t h[GIII_PKG_HEADER_SIZE];
    err = read_exact(fs, fd, h, sizeof(h));
    if (err == GIII_OK) {
        err = parse_head(p, h, st.size, false, why, why_len);
    }
    if (err == GIII_OK) {
        err = load_meta(p, fs, fd, why, why_len);
    }
    /* Whole-archive hash (what the official index pins) and the signature block. */
    if (err == GIII_OK) {
        giii_sha256_t c;
        giii_sha256_init(&c);
        giii_sha256_update(&c, p->header, GIII_PKG_HEADER_SIZE);
        giii_sha256_update(&c, p->manifest, p->manifest_len);
        giii_sha256_update(&c, p->index, p->index_len);
        uint8_t buf[512];
        uint64_t left = st.size - p->payload_offset;
        uint64_t payload_left = p->payload_len;
        uint8_t sig[GIII_PKG_SIG_SIZE];
        size_t sig_have = 0;
        while (err == GIII_OK && left > 0) {
            size_t n = left < sizeof(buf) ? (size_t)left : sizeof(buf);
            err = read_exact(fs, fd, buf, n);
            if (err != GIII_OK) {
                break;
            }
            giii_sha256_update(&c, buf, n);
            size_t pay = payload_left < n ? (size_t)payload_left : n;
            if (n > pay) {
                memcpy(sig + sig_have, buf + pay, n - pay);
                sig_have += n - pay;
            }
            payload_left -= pay;
            left -= n;
        }
        giii_sha256_final(&c, p->archive_sha256);
        if (err == GIII_OK && sig_have == GIII_PKG_SIG_SIZE) {
            if (memcmp(sig, "GSG1", 4) != 0 || le16(sig + 4) != 1 || le16(sig + 6) != 0) {
                err = why_err(GIII_ERR_CORRUPT, why, why_len, "unknown signature block");
            } else {
                uint8_t msg[sizeof(SIG_DOMAIN) + GIII_SHA256_LEN];
                memcpy(msg, SIG_DOMAIN, sizeof(SIG_DOMAIN));
                giii_pkg_meta_digest(p, msg + sizeof(SIG_DOMAIN));
                if (!giii_ed25519_verify(sig + 40, sig + 8, msg, sizeof(msg))) {
                    err = why_err(GIII_ERR_DENIED, why, why_len, "signature does not verify");
                } else {
                    p->is_signed = true;
                    memcpy(p->pubkey, sig + 8, GIII_ED25519_PUB_LEN);
                    giii_pkg_key_id(p->pubkey, p->key_id);
                }
            }
        }
    }
    fs->close(fs->ctx, fd);
    if (err != GIII_OK) {
        giii_pkg_close(p);
    }
    return err;
}

void giii_pkg_close(giii_pkg_t *p)
{
    free(p->manifest);
    free(p->index);
    p->manifest = NULL;
    p->index = NULL;
}

static giii_err_t copy_entry(const giii_fs_t *fs, int in, const giii_pkg_entry_t *e,
                             const char *dest)
{
    int out = fs->open(fs->ctx, dest, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_EXCLUSIVE);
    if (out < 0) {
        return (giii_err_t)out;
    }
    giii_sha256_t c;
    giii_sha256_init(&c);
    uint8_t buf[512];
    uint32_t left = e->size;
    giii_err_t err = GIII_OK;
    while (left > 0 && err == GIII_OK) {
        size_t n = left < sizeof(buf) ? left : sizeof(buf);
        err = read_exact(fs, in, buf, n);
        if (err == GIII_OK) {
            giii_sha256_update(&c, buf, n);
            err = giii_fs_write_all(fs, out, buf, n);
        }
        left -= (uint32_t)n;
    }
    if (err == GIII_OK) {
        err = fs->sync(fs->ctx, out);
    }
    fs->close(fs->ctx, out);
    if (err == GIII_OK) {
        uint8_t d[GIII_SHA256_LEN];
        giii_sha256_final(&c, d);
        if (!giii_ct_equal(d, e->sha256, sizeof(d))) {
            err = GIII_ERR_CORRUPT;
        }
    }
    return err;
}

giii_err_t giii_pkg_extract(const giii_pkg_t *p, const giii_fs_t *fs, const char *archive,
                            const char *dest_dir, char *why, size_t why_len)
{
    int in = fs->open(fs->ctx, archive, GIII_FS_READ);
    if (in < 0) {
        return why_err((giii_err_t)in, why, why_len, "cannot reopen package");
    }
    giii_err_t err = fs->seek(fs->ctx, in, p->payload_offset);
    for (uint32_t i = 0; i < p->entry_count && err == GIII_OK; i++) {
        giii_pkg_entry_t e;
        giii_pkg_entry(p, i, &e);
        char dest[GIII_PATH_MAX * 2];
        if (snprintf(dest, sizeof(dest), "%s/%s", dest_dir, e.path) >= (int)sizeof(dest)) {
            err = GIII_ERR_OVERFLOW;
            break;
        }
        char dir[GIII_PATH_MAX * 2];
        memcpy(dir, dest, sizeof(dir));
        *strrchr(dir, '/') = '\0';
        err = giii_fs_mkdirs(fs, dir);
        if (err == GIII_OK) {
            err = copy_entry(fs, in, &e, dest);
        }
        if (err != GIII_OK) {
            why_err(err, why, why_len, "extracting %s failed (%s)", e.path, giii_err_name(err));
        }
    }
    fs->close(fs->ctx, in);
    return err;
}

giii_err_t giii_pkg_verify_tree(const giii_pkg_t *p, const giii_fs_t *fs, const char *dir,
                                char *why, size_t why_len)
{
    for (uint32_t i = 0; i < p->entry_count; i++) {
        giii_pkg_entry_t e;
        giii_pkg_entry(p, i, &e);
        char path[GIII_PATH_MAX * 2];
        (void)snprintf(path, sizeof(path), "%s/%s", dir, e.path);
        giii_fs_stat_t st;
        if (fs->stat(fs->ctx, path, &st) != GIII_OK || st.size != e.size) {
            return why_err(GIII_ERR_CORRUPT, why, why_len, "%s is missing or resized", e.path);
        }
        int fd = fs->open(fs->ctx, path, GIII_FS_READ);
        if (fd < 0) {
            return why_err((giii_err_t)fd, why, why_len, "cannot read %s", e.path);
        }
        giii_sha256_t c;
        giii_sha256_init(&c);
        uint8_t buf[512];
        uint32_t left = e.size;
        giii_err_t err = GIII_OK;
        while (left > 0 && err == GIII_OK) {
            size_t n = left < sizeof(buf) ? left : sizeof(buf);
            err = read_exact(fs, fd, buf, n);
            giii_sha256_update(&c, buf, n);
            left -= (uint32_t)n;
        }
        fs->close(fs->ctx, fd);
        uint8_t d[GIII_SHA256_LEN];
        giii_sha256_final(&c, d);
        if (err != GIII_OK || !giii_ct_equal(d, e.sha256, sizeof(d))) {
            return why_err(GIII_ERR_CORRUPT, why, why_len, "%s was modified", e.path);
        }
    }
    return GIII_OK;
}

giii_err_t giii_pkg_write_seal(const giii_pkg_t *p, const giii_fs_t *fs, const char *path)
{
    int fd = fs->open(fs->ctx, path, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
    if (fd < 0) {
        return (giii_err_t)fd;
    }
    giii_err_t err = giii_fs_write_all(fs, fd, p->header, GIII_PKG_HEADER_SIZE);
    if (err == GIII_OK) {
        err = giii_fs_write_all(fs, fd, p->manifest, p->manifest_len);
    }
    if (err == GIII_OK) {
        err = giii_fs_write_all(fs, fd, p->index, p->index_len);
    }
    if (err == GIII_OK) {
        err = fs->sync(fs->ctx, fd);
    }
    fs->close(fs->ctx, fd);
    return err;
}

giii_err_t giii_pkg_open_seal(giii_pkg_t *p, const giii_fs_t *fs, const char *path, char *why,
                              size_t why_len)
{
    memset(p, 0, sizeof(*p));
    giii_fs_stat_t st;
    giii_err_t err = fs->stat(fs->ctx, path, &st);
    if (err != GIII_OK) {
        return why_err(err, why, why_len, "seal missing");
    }
    int fd = fs->open(fs->ctx, path, GIII_FS_READ);
    if (fd < 0) {
        return (giii_err_t)fd;
    }
    uint8_t h[GIII_PKG_HEADER_SIZE];
    err = read_exact(fs, fd, h, sizeof(h));
    if (err == GIII_OK) {
        err = parse_head(p, h, st.size, true, why, why_len);
    }
    if (err == GIII_OK) {
        err = load_meta(p, fs, fd, why, why_len);
    }
    fs->close(fs->ctx, fd);
    if (err != GIII_OK) {
        giii_pkg_close(p);
    }
    return err;
}
