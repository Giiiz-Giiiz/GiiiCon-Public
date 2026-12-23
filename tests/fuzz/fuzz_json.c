/* libFuzzer target: the strict JSON tokenizer must never crash or read out of bounds. */
#include <stddef.h>
#include <stdint.h>

#include "giii/json.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static giii_json_tok_t toks[128];
    giii_json_t j;
    if (giii_json_parse(&j, (const char *)data, size, toks, 128, 8) == GIII_OK) {
        char buf[64];
        for (uint32_t i = 0; i < j.ntoks; i++) {
            (void)giii_json_str(&j, (int)i, buf, sizeof(buf));
            uint32_t v;
            (void)giii_json_u32(&j, (int)i, &v);
        }
        (void)giii_json_find(&j, 0, "id");
    }
    return 0;
}
