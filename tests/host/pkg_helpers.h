/* Loads host fixture files into a memfs for package tests. */
#pragma once

#include <stdio.h>
#include <stdlib.h>

#include "giii/storage/memfs.h"

static long read_host_file(const char *path, uint8_t **out)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *out = malloc((size_t)n + 1);
    if (fread(*out, 1, (size_t)n, f) != (size_t)n) {
        n = -1;
    }
    fclose(f);
    if (n >= 0) {
        (*out)[n] = 0;
    }
    return n;
}

static void put_bytes(const giii_fs_t *fs, const char *path, const uint8_t *data, size_t len)
{
    char dir[160];
    snprintf(dir, sizeof(dir), "%s", path);
    *strrchr(dir, '/') = '\0';
    if (dir[0]) {
        giii_fs_mkdirs(fs, dir);
    }
    int fd = fs->open(fs->ctx, path, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
    giii_fs_write_all(fs, fd, data, len);
    fs->sync(fs->ctx, fd);
    fs->close(fs->ctx, fd);
}

/* Copies tests/fixtures/packages/<name> to <dest> on the memfs; returns its size. */
static long load_fixture(const giii_fs_t *fs, const char *name, const char *dest)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/packages/%s", GIII_FIXTURES, name);
    uint8_t *buf;
    long n = read_host_file(path, &buf);
    if (n >= 0) {
        put_bytes(fs, dest, buf, (size_t)n);
        free(buf);
    }
    return n;
}
