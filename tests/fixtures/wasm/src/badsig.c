#include <stdint.h>
__attribute__((import_module("giii"), import_name("log"))) int64_t bad_log(int64_t);
int32_t giii_event(int32_t t, int32_t a, int32_t b, int32_t h, int64_t us)
{
    return (int32_t)bad_log(us) + t + a + b + h;
}
