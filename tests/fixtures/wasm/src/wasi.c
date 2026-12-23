#include <stdint.h>
__attribute__((import_module("wasi_snapshot_preview1"),
               import_name("fd_write"))) int32_t fd_write(int32_t, int32_t, int32_t, int32_t);
int32_t giii_event(int32_t t, int32_t a, int32_t b, int32_t h, int64_t us)
{
    return fd_write(t, a, b, h) + (int32_t)us;
}
