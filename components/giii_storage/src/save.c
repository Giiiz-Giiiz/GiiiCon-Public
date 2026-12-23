#include "giii/storage/save.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC 0x31565347u /* "GSV1" little-endian */

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

typedef struct {
    uint32_t gen;
    uint32_t schema;
    uint32_t len;
    uint32_t payload_crc;
} header_t;

static void encode_header(uint8_t *h, const header_t *v)
{
    memset(h, 0, GIII_SAVE_HEADER_SIZE);
    put32(h + 0, MAGIC);
    h[4] = 1; /* header version */
    put32(h + 8, v->gen);
    put32(h + 12, v->schema);
    put32(h + 16, v->len);
    put32(h + 20, v->payload_crc);
    put32(h + 28, giii_crc32(0, h, 28));
}

typedef enum { HDR_OK, HDR_ABSENT, HDR_BAD } hdr_state_t;

/* ABSENT: no magic (never written / preallocated zeros). BAD: magic present but damaged. */
static hdr_state_t decode_header(const uint8_t *h, header_t *v)
{
    if (get32(h) != MAGIC) {
        return HDR_ABSENT;
    }
    if (h[4] != 1 || get32(h + 28) != giii_crc32(0, h, 28)) {
        return HDR_BAD;
    }
    v->gen = get32(h + 8);
    v->schema = get32(h + 12);
    v->len = get32(h + 16);
    v->payload_crc = get32(h + 20);
    return HDR_OK;
}

giii_err_t giii_save_check_slot(const char *slot)
{
    if (slot == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    size_t n = strlen(slot);
    if (n == 0 || n > GIII_SAVE_SLOT_MAX) {
        return GIII_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < n; i++) {
        char c = slot[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return GIII_ERR_INVALID_ARG;
        }
    }
    return GIII_OK;
}

giii_err_t giii_saves_init(giii_saves_t *s, const giii_fs_t *fs, const char *dir, uint8_t keep)
{
    if (s == NULL || fs == NULL || dir == NULL || keep < 2 || keep > GIII_SAVE_MAX_GENERATIONS) {
        return GIII_ERR_INVALID_ARG;
    }
    if (snprintf(s->dir, sizeof(s->dir), "%s", dir) >= (int)sizeof(s->dir)) {
        return GIII_ERR_OVERFLOW;
    }
    s->fs = fs;
    s->keep = keep;
    return giii_fs_mkdirs(fs, dir);
}

static int path_for(const giii_saves_t *s, const char *slot, uint32_t gen, const char *ext,
                    char *out, size_t cap)
{
    int n = snprintf(out, cap, "%s/%s.%08x.%s", s->dir, slot, (unsigned)gen, ext);
    return (n < 0 || (size_t)n >= cap) ? -1 : 0;
}

typedef struct {
    const char *slot;
    size_t slot_len;
    uint32_t gens[GIII_SAVE_MAX_GENERATIONS * 2];
    uint64_t sizes[GIII_SAVE_MAX_GENERATIONS * 2];
    size_t count;
    uint32_t max_gen; /* across .sav and .bad, so numbers are never reused */
} scan_t;

static int scan_cb(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    scan_t *sc = ctx;
    if (is_dir || strncmp(name, sc->slot, sc->slot_len) != 0 || name[sc->slot_len] != '.') {
        return 0;
    }
    const char *g = name + sc->slot_len + 1;
    char *end = NULL;
    unsigned long gen = strtoul(g, &end, 16);
    if (end != g + 8) {
        return 0;
    }
    if (gen > sc->max_gen) {
        sc->max_gen = (uint32_t)gen;
    }
    if (strcmp(end, ".sav") != 0 || sc->count >= sizeof(sc->gens) / sizeof(sc->gens[0])) {
        return 0;
    }
    sc->gens[sc->count] = (uint32_t)gen;
    sc->sizes[sc->count++] = size;
    return 0;
}

static giii_err_t scan(giii_saves_t *s, const char *slot, scan_t *sc)
{
    memset(sc, 0, sizeof(*sc));
    sc->slot = slot;
    sc->slot_len = strlen(slot);
    giii_err_t err = s->fs->list(s->fs->ctx, s->dir, scan_cb, sc);
    if (err != GIII_OK) {
        return err;
    }
    /* newest first */
    for (size_t i = 1; i < sc->count; i++) {
        for (size_t j = i; j > 0 && sc->gens[j] > sc->gens[j - 1]; j--) {
            uint32_t g = sc->gens[j];
            sc->gens[j] = sc->gens[j - 1];
            sc->gens[j - 1] = g;
            uint64_t z = sc->sizes[j];
            sc->sizes[j] = sc->sizes[j - 1];
            sc->sizes[j - 1] = z;
        }
    }
    return GIII_OK;
}

typedef enum {
    FILE_VALID,
    FILE_TORN,    /* shorter than its header claims / no header: interrupted write */
    FILE_CORRUPT, /* complete but CRC mismatch: media corruption */
    FILE_TOO_BIG, /* valid header, caller buffer too small */
} verdict_t;

/* Reads and verifies one generation. buf may be NULL to verify via a temporary buffer. */
static verdict_t check_file(giii_saves_t *s, const char *path, uint64_t size, void *buf,
                            uint32_t cap, header_t *hdr, giii_err_t *io)
{
    *io = GIII_OK;
    if (size < GIII_SAVE_HEADER_SIZE) {
        return FILE_TORN;
    }
    int fd = s->fs->open(s->fs->ctx, path, GIII_FS_READ);
    if (fd < 0) {
        *io = (giii_err_t)fd;
        return FILE_TORN;
    }
    uint8_t h[GIII_SAVE_HEADER_SIZE];
    verdict_t v = FILE_VALID;
    giii_err_t err = giii_fs_read_all(s->fs, fd, h, sizeof(h));
    hdr_state_t hs = err == GIII_OK ? decode_header(h, hdr) : HDR_ABSENT;
    if (hs != HDR_OK) {
        if (err == GIII_ERR_IO) {
            *io = err;
        }
        s->fs->close(s->fs->ctx, fd);
        return hs == HDR_BAD ? FILE_CORRUPT : FILE_TORN;
    }
    if (size != (uint64_t)GIII_SAVE_HEADER_SIZE + hdr->len) {
        s->fs->close(s->fs->ctx, fd);
        return size < (uint64_t)GIII_SAVE_HEADER_SIZE + hdr->len ? FILE_TORN : FILE_CORRUPT;
    }
    void *tmp = NULL;
    void *dst = buf;
    if (buf == NULL || hdr->len > cap) {
        if (buf != NULL) {
            v = FILE_TOO_BIG; /* still verify so the caller knows the size is real */
        }
        tmp = malloc(hdr->len ? hdr->len : 1);
        if (tmp == NULL) {
            s->fs->close(s->fs->ctx, fd);
            *io = GIII_ERR_NO_MEM;
            return FILE_TORN;
        }
        dst = tmp;
    }
    err = giii_fs_read_all(s->fs, fd, dst, hdr->len);
    s->fs->close(s->fs->ctx, fd);
    if (err != GIII_OK) {
        free(tmp);
        *io = err;
        return FILE_TORN;
    }
    bool crc_ok = giii_crc32(0, dst, hdr->len) == hdr->payload_crc;
    free(tmp);
    if (!crc_ok) {
        return FILE_CORRUPT;
    }
    return v;
}

/* Header-only check: magic/CRC ok and size matches. Cheap, used for pruning. */
static bool looks_complete(giii_saves_t *s, const char *path, uint64_t size)
{
    if (size < GIII_SAVE_HEADER_SIZE) {
        return false;
    }
    int fd = s->fs->open(s->fs->ctx, path, GIII_FS_READ);
    if (fd < 0) {
        return false;
    }
    uint8_t h[GIII_SAVE_HEADER_SIZE];
    header_t hdr;
    bool ok = giii_fs_read_all(s->fs, fd, h, sizeof(h)) == GIII_OK &&
              decode_header(h, &hdr) == HDR_OK && size == (uint64_t)GIII_SAVE_HEADER_SIZE + hdr.len;
    s->fs->close(s->fs->ctx, fd);
    return ok;
}

giii_err_t giii_save_write(giii_saves_t *s, const char *slot, uint32_t schema, const void *data,
                           uint32_t len)
{
    giii_err_t err = giii_save_check_slot(slot);
    if (err != GIII_OK || (len > 0 && data == NULL)) {
        return GIII_ERR_INVALID_ARG;
    }
    scan_t sc;
    err = scan(s, slot, &sc);
    if (err != GIII_OK) {
        return err;
    }
    header_t hdr = {.gen = sc.max_gen + 1,
                    .schema = schema,
                    .len = len,
                    .payload_crc = giii_crc32(0, data, len)};
    char path[GIII_PATH_MAX + 32];
    if (path_for(s, slot, hdr.gen, "sav", path, sizeof(path)) != 0) {
        return GIII_ERR_OVERFLOW;
    }
    uint64_t free_b = 0, total = 0;
    if (s->fs->space(s->fs->ctx, &free_b, &total) == GIII_OK &&
        free_b < (uint64_t)len + GIII_SAVE_HEADER_SIZE) {
        return GIII_ERR_NO_SPACE; /* refuse before touching anything */
    }
    int fd = s->fs->open(s->fs->ctx, path, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_EXCLUSIVE);
    if (fd < 0) {
        return (giii_err_t)fd;
    }
    uint8_t h[GIII_SAVE_HEADER_SIZE];
    encode_header(h, &hdr);
    err = giii_fs_write_all(s->fs, fd, h, sizeof(h));
    if (err == GIII_OK) {
        err = giii_fs_write_all(s->fs, fd, data, len);
    }
    if (err == GIII_OK) {
        err = s->fs->sync(s->fs->ctx, fd); /* the commit point */
    }
    giii_err_t cerr = s->fs->close(s->fs->ctx, fd);
    if (err == GIII_OK) {
        err = cerr;
    }
    if (err != GIII_OK) {
        s->fs->unlink(s->fs->ctx, path); /* best effort; reconcile handles the rest */
        return err;
    }
    /*
     * Prune: keep the newest `keep` generations that look complete (the new one
     * included). Torn files are not counted, so they never push out valid ones.
     */
    size_t valid = 1;
    for (size_t i = 0; i < sc.count; i++) {
        char old[GIII_PATH_MAX + 32];
        if (path_for(s, slot, sc.gens[i], "sav", old, sizeof(old)) != 0 ||
            !looks_complete(s, old, sc.sizes[i])) {
            continue;
        }
        if (++valid > s->keep) {
            s->fs->unlink(s->fs->ctx, old);
        }
    }
    return GIII_OK;
}

static giii_err_t read_impl(giii_saves_t *s, const char *slot, bool any_gen, uint32_t want_gen,
                            void *buf, uint32_t cap, giii_save_info_t *info)
{
    giii_err_t err = giii_save_check_slot(slot);
    if (err != GIII_OK) {
        return err;
    }
    giii_save_info_t local;
    if (info == NULL) {
        info = &local;
    }
    memset(info, 0, sizeof(*info));
    scan_t sc;
    err = scan(s, slot, &sc);
    if (err != GIII_OK) {
        return err;
    }
    bool seen = false;
    for (size_t i = 0; i < sc.count; i++) {
        if (!any_gen && sc.gens[i] != want_gen) {
            continue;
        }
        seen = true;
        char path[GIII_PATH_MAX + 32];
        if (path_for(s, slot, sc.gens[i], "sav", path, sizeof(path)) != 0) {
            return GIII_ERR_OVERFLOW;
        }
        header_t hdr;
        giii_err_t io;
        verdict_t v = check_file(s, path, sc.sizes[i], buf, cap, &hdr, &io);
        if (io == GIII_ERR_IO || io == GIII_ERR_NO_MEM) {
            return io; /* the medium failed: do not guess */
        }
        if (v == FILE_VALID || v == FILE_TOO_BIG) {
            info->generation = hdr.gen;
            info->schema = hdr.schema;
            info->length = hdr.len;
            info->fell_back = info->invalid_newer > 0;
            return v == FILE_VALID ? GIII_OK : GIII_ERR_OVERFLOW;
        }
        info->invalid_newer++;
    }
    if (!seen) {
        return GIII_ERR_NOT_FOUND;
    }
    return GIII_ERR_CORRUPT;
}

giii_err_t giii_save_read(giii_saves_t *s, const char *slot, void *buf, uint32_t cap,
                          giii_save_info_t *info)
{
    return read_impl(s, slot, true, 0, buf, cap, info);
}

giii_err_t giii_save_read_generation(giii_saves_t *s, const char *slot, uint32_t generation,
                                     void *buf, uint32_t cap, giii_save_info_t *info)
{
    return read_impl(s, slot, false, generation, buf, cap, info);
}

size_t giii_save_generations(giii_saves_t *s, const char *slot, uint32_t *gens, size_t max)
{
    scan_t sc;
    if (giii_save_check_slot(slot) != GIII_OK || scan(s, slot, &sc) != GIII_OK) {
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i < sc.count && n < max; i++) {
        char path[GIII_PATH_MAX + 32];
        header_t hdr;
        giii_err_t io;
        if (path_for(s, slot, sc.gens[i], "sav", path, sizeof(path)) == 0 &&
            check_file(s, path, sc.sizes[i], NULL, 0, &hdr, &io) == FILE_VALID) {
            gens[n++] = sc.gens[i];
        }
    }
    return n;
}

typedef struct {
    giii_saves_t *s;
    giii_err_t err;
    char slots[32][GIII_SAVE_SLOT_MAX + 1];
    size_t count;
} slots_t;

static int slots_cb(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    (void)size;
    slots_t *sl = ctx;
    const char *dot = strchr(name, '.');
    if (is_dir || dot == NULL || (size_t)(dot - name) > GIII_SAVE_SLOT_MAX) {
        return 0;
    }
    char slot[GIII_SAVE_SLOT_MAX + 1];
    memcpy(slot, name, (size_t)(dot - name));
    slot[dot - name] = '\0';
    for (size_t i = 0; i < sl->count; i++) {
        if (strcmp(sl->slots[i], slot) == 0) {
            return 0;
        }
    }
    if (sl->count < 32) {
        memcpy(sl->slots[sl->count++], slot, sizeof(slot));
    }
    return 0;
}

static giii_err_t reconcile_slot(giii_saves_t *s, const char *slot, giii_save_reconcile_t *rep)
{
    scan_t sc;
    giii_err_t err = scan(s, slot, &sc);
    if (err != GIII_OK) {
        return err;
    }
    size_t kept = 0;
    for (size_t i = 0; i < sc.count; i++) {
        char path[GIII_PATH_MAX + 32];
        if (path_for(s, slot, sc.gens[i], "sav", path, sizeof(path)) != 0) {
            return GIII_ERR_OVERFLOW;
        }
        header_t hdr;
        giii_err_t io;
        verdict_t v = check_file(s, path, sc.sizes[i], NULL, 0, &hdr, &io);
        if (io == GIII_ERR_IO) {
            return io;
        }
        if (v == FILE_TORN) {
            if (s->fs->unlink(s->fs->ctx, path) == GIII_OK) {
                rep->removed_torn++;
            }
        } else if (v == FILE_CORRUPT) {
            char bad[GIII_PATH_MAX + 32];
            if (path_for(s, slot, sc.gens[i], "bad", bad, sizeof(bad)) == 0 &&
                s->fs->rename(s->fs->ctx, path, bad) == GIII_OK) {
                rep->quarantined++;
            }
        } else if (++kept > s->keep) {
            if (s->fs->unlink(s->fs->ctx, path) == GIII_OK) {
                rep->pruned++;
            }
        }
    }
    return GIII_OK;
}

giii_err_t giii_save_reconcile(giii_saves_t *s, giii_save_reconcile_t *report)
{
    giii_save_reconcile_t local;
    if (report == NULL) {
        report = &local;
    }
    memset(report, 0, sizeof(*report));
    static slots_t sl; /* large; reconcile runs on one task at mount time */
    memset(&sl, 0, sizeof(sl));
    sl.s = s;
    giii_err_t err = s->fs->list(s->fs->ctx, s->dir, slots_cb, &sl);
    if (err != GIII_OK) {
        return err;
    }
    for (size_t i = 0; i < sl.count; i++) {
        if (giii_save_check_slot(sl.slots[i]) != GIII_OK) {
            continue;
        }
        err = reconcile_slot(s, sl.slots[i], report);
        if (err != GIII_OK) {
            return err;
        }
    }
    return GIII_OK;
}

giii_err_t giii_save_delete(giii_saves_t *s, const char *slot)
{
    scan_t sc;
    giii_err_t err = giii_save_check_slot(slot);
    if (err == GIII_OK) {
        err = scan(s, slot, &sc);
    }
    if (err != GIII_OK) {
        return err;
    }
    for (size_t i = 0; i < sc.count; i++) {
        char path[GIII_PATH_MAX + 32];
        if (path_for(s, slot, sc.gens[i], "sav", path, sizeof(path)) == 0) {
            err = s->fs->unlink(s->fs->ctx, path);
            if (err != GIII_OK && err != GIII_ERR_NOT_FOUND) {
                return err;
            }
        }
    }
    return sc.count > 0 ? GIII_OK : GIII_ERR_NOT_FOUND;
}

giii_err_t giii_save_migrate(giii_saves_t *s, const char *slot, uint32_t target_schema,
                             giii_save_migrate_fn fn, void *ctx, void *scratch_in,
                             void *scratch_out, uint32_t scratch_cap)
{
    giii_save_info_t info;
    giii_err_t err = giii_save_read(s, slot, scratch_in, scratch_cap, &info);
    if (err != GIII_OK) {
        return err;
    }
    if (info.schema == target_schema) {
        return GIII_OK;
    }
    if (info.schema > target_schema) {
        return GIII_ERR_INCOMPATIBLE; /* written by a newer app version */
    }
    uint32_t out_len = 0;
    err = fn(ctx, info.schema, scratch_in, info.length, scratch_out, scratch_cap, &out_len);
    if (err != GIII_OK) {
        return err; /* nothing written; the old generation stays current */
    }
    if (out_len > scratch_cap) {
        return GIII_ERR_OVERFLOW;
    }
    return giii_save_write(s, slot, target_schema, scratch_out, out_len);
}

giii_err_t giii_save_read_compatible(giii_saves_t *s, const char *slot, uint32_t max_schema,
                                     void *buf, uint32_t cap, giii_save_info_t *info)
{
    uint32_t gens[8];
    size_t n = giii_save_generations(s, slot, gens, 8);
    giii_err_t last = GIII_ERR_NOT_FOUND;
    for (size_t i = 0; i < n; i++) {
        last = giii_save_read_generation(s, slot, gens[i], buf, cap, info);
        if (last == GIII_OK && info->schema <= max_schema) {
            info->fell_back = i > 0;
            info->invalid_newer = (uint8_t)i;
            return GIII_OK;
        }
        if (last == GIII_OK) {
            last = GIII_ERR_INCOMPATIBLE;
        }
    }
    return last;
}
