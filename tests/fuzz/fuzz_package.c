/* libFuzzer target: open + extract an arbitrary file as a package on a memfs. */
#include <stddef.h>
#include <stdint.h>

#include "giii/pkg/container.h"
#include "giii/storage/memfs.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static giii_memfs_t mem;
    giii_fs_t fs;
    giii_memfs_free(&mem);
    giii_memfs_init(&mem, &fs, 4u << 20);
    int fd = fs.open(fs.ctx, "/p.giii", GIII_FS_WRITE | GIII_FS_CREATE);
    giii_fs_write_all(&fs, fd, data, size);
    fs.close(fs.ctx, fd);
    giii_pkg_t p;
    char why[128];
    if (giii_pkg_open(&p, &fs, "/p.giii", why, sizeof(why)) == GIII_OK) {
        (void)giii_pkg_extract(&p, &fs, "/p.giii", "/out", why, sizeof(why));
        giii_pkg_close(&p);
    }
    return 0;
}
