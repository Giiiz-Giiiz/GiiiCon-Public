/* libFuzzer target: POSIX TZ strings, then the offsets and local conversions of whatever parsed. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "giii/time/tz.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char s[GIII_TZ_STRING_MAX + 16];
    if (size >= sizeof(s)) {
        size = sizeof(s) - 1;
    }
    memcpy(s, data, size);
    s[size] = '\0';
    giii_tzrule_t tz;
    if (giii_tz_parse(s, &tz) != GIII_TZ_OK) {
        return 0;
    }
    for (int64_t t = -86400LL * 400; t < 4102444800LL; t += 86400LL * 97 + 3607) {
        bool dst;
        int32_t off = giii_tz_offset_at(&tz, t, &dst);
        int64_t utc;
        (void)giii_tz_local_to_utc(&tz, t + off, &utc);
    }
    return 0;
}
