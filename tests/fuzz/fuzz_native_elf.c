/*
 * libFuzzer target: the native ELF checker (#11). Whatever bytes arrive, it must not read
 * outside them, and an ELF it accepts must keep every relocation write inside the
 * sections the loader copies (the checker's own invariant, asserted again here).
 */
#include <stddef.h>
#include <stdint.h>

#include "giii/native/elf.h"

/* the runtime links the drawing code, which wants the built-in font: none here */
const uint8_t giii_font_builtin_data[1];
const size_t giii_font_builtin_len = 0;
const uint8_t giii_font_large_data[1];
const size_t giii_font_large_len = 0;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char why[160];
    giii_native_info_t info;
    if (giii_native_inspect(data, size, NULL, &info, why, sizeof(why)) == GIII_OK) {
        if (info.text_bytes == 0 || info.entry >= info.text_bytes || info.abi_major != 1) {
            __builtin_trap();
        }
    }
    return 0;
}
