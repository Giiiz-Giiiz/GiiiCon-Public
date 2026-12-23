/* libFuzzer target: manifest parsing on arbitrary bytes. */
#include <stddef.h>
#include <stdint.h>

#include "giii/pkg/manifest.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    giii_manifest_t m;
    char why[128];
    (void)giii_manifest_parse((const char *)data, size, &m, why, sizeof(why));
    return 0;
}
