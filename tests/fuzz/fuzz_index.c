/*
 * libFuzzer target: the official index client (#19). A mirror can serve any
 * bytes: the input becomes one of the files of an otherwise valid site
 * (selected by the first byte) and the device refreshes and browses it.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/index/fetch_fs.h"
#include "giii/storage/memfs.h"

static giii_memfs_t sys_mem, site_mem;
static giii_fs_t sys, site;
static uint8_t *anchor;
static long anchor_len;

static long slurp(const char *path, uint8_t **out)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *out = malloc((size_t)n);
    if (fread(*out, 1, (size_t)n, f) != (size_t)n) {
        n = -1;
    }
    fclose(f);
    return n;
}

static int64_t now_fn(void *ctx, bool *trusted)
{
    (void)ctx;
    *trusted = true;
    return 1790000000;
}

static void put(const char *path, const uint8_t *d, size_t n)
{
    char dir[128];
    snprintf(dir, sizeof(dir), "%s", path);
    *strrchr(dir, '/') = '\0';
    giii_fs_mkdirs(&site, dir);
    int fd = site.open(site.ctx, path, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
    giii_fs_write_all(&site, fd, d, n);
    site.close(site.ctx, fd);
}

static void copy_fixture(const char *rel)
{
    char p[512];
    snprintf(p, sizeof(p), "%s/index/site1/%s", GIII_FIXTURES, rel);
    uint8_t *b;
    long n = slurp(p, &b);
    if (n >= 0) {
        char dst[160];
        snprintf(dst, sizeof(dst), "/site/%s", rel);
        put(dst, b, (size_t)n);
        free(b);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (anchor == NULL) {
        char p[512];
        snprintf(p, sizeof(p), "%s/index/site1/root/1.gix", GIII_FIXTURES);
        anchor_len = slurp(p, &anchor);
        if (anchor_len <= 0) {
            __builtin_trap();
        }
    }
    if (size == 0) {
        return 0;
    }
    giii_memfs_init(&sys_mem, &sys, 1u << 20);
    giii_memfs_init(&site_mem, &site, 1u << 20);
    copy_fixture("timestamp.gix");
    copy_fixture("snapshot/1.gix");
    copy_fixture("targets/apps-0.1.gix");
    copy_fixture("targets/themes-0.1.gix");
    copy_fixture("targets/profiles-0.1.gix");
    static const char *targets[] = {"/site/timestamp.gix", "/site/snapshot/1.gix",
                                    "/site/targets/apps-0.1.gix", "/site/root/2.gix"};
    put(targets[data[0] % 4], data + 1, size - 1);
    giii_idx_fs_site_t f = {.fs = &site, .root = "/site"};
    giii_index_config_t cfg = {.fs = &sys,
                               .dir = "/idx",
                               .anchor = anchor,
                               .anchor_len = (size_t)anchor_len,
                               .get = giii_idx_fs_get,
                               .get_ctx = &f,
                               .now = now_fn,
                               .build_epoch = 1789000000};
    static giii_index_t x;
    if (giii_index_init(&x, &cfg) == GIII_OK) {
        (void)giii_index_refresh(&x);
        giii_idx_entry_t e[4];
        uint32_t n, next;
        (void)giii_index_list(&x, -1, 0, e, 4, &n, &next);
        giii_index_deinit(&x);
    }
    giii_memfs_free(&sys_mem);
    giii_memfs_free(&site_mem);
    return 0;
}
