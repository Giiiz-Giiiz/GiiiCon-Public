#include <stdint.h>
__attribute__((import_module("giii"), import_name("format_disk"))) void format_disk(void);
int32_t giii_event(int32_t t, int32_t a, int32_t b, int32_t h, int64_t us)
{
    format_disk();
    return t + a + b + h + (int32_t)us;
}
