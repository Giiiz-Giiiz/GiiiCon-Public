#include "giii/index/fetch_fs.h"

#include <stdio.h>
#include <string.h>

giii_err_t giii_idx_fs_get(void *ctx, const char *name, uint64_t offset, uint32_t max_total,
                           giii_idx_sink_fn sink, void *sink_ctx)
{
    giii_idx_fs_site_t *s = ctx;
    if (strstr(name, "..") != NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    char path[256];
    (void)snprintf(path, sizeof(path), "%s/%s", s->root, name);
    int fd = s->fs->open(s->fs->ctx, path, GIII_FS_READ);
    if (fd < 0) {
        return fd == GIII_ERR_NOT_FOUND ? GIII_ERR_NOT_FOUND : (giii_err_t)fd;
    }
    giii_err_t err = offset > 0 ? s->fs->seek(s->fs->ctx, fd, offset) : GIII_OK;
    uint8_t buf[1024];
    uint64_t sent = 0;
    while (err == GIII_OK) {
        long n = s->fs->read(s->fs->ctx, fd, buf, sizeof(buf));
        if (n < 0) {
            err = (giii_err_t)n;
            break;
        }
        if (n == 0) {
            break;
        }
        if (sent + (uint64_t)n > max_total) {
            err = GIII_ERR_OVERFLOW; /* the pin says less: stop reading, never buffer the rest */
            break;
        }
        if (s->fail_after != 0 && sent + (uint64_t)n > s->fail_after) {
            s->fail_after = 0; /* one simulated drop */
            err = GIII_ERR_IO;
            break;
        }
        err = sink(sink_ctx, buf, (size_t)n);
        sent += (uint64_t)n;
    }
    (void)s->fs->close(s->fs->ctx, fd);
    return err;
}
