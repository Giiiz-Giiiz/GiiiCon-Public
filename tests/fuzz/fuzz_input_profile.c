/* libFuzzer target: input profile import (shared / downloaded profiles). */
#include <stddef.h>
#include <stdint.h>

#include "giii/input/input.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static giii_input_profile_t p;
    char why[128];
    if (giii_input_profile_from_json(&p, (const char *)data, size, why, sizeof(why)) == GIII_OK &&
        giii_input_profile_validate(&p, why, sizeof(why)) != GIII_OK) {
        __builtin_trap(); /* an accepted import is always a valid profile */
    }
    return 0;
}
