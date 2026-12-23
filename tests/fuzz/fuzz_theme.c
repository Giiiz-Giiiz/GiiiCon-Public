/*
 * libFuzzer target: theme.json (#23) and the BMP decoder behind wallpapers and icons.
 * The first byte picks the parser; neither may read outside the input, and an accepted
 * theme must keep its readability promise.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "giii/gfx/image.h"
#include "giii/theme.h"

const uint8_t giii_font_builtin_data[1];
const size_t giii_font_builtin_len = 0;
const uint8_t giii_font_large_data[1];
const size_t giii_font_large_len = 0;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1) {
        return 0;
    }
    char why[200];
    if (data[0] & 1u) {
        giii_theme_t t;
        if (giii_theme_parse((const char *)data + 1, size - 1, &t, why, sizeof(why)) == GIII_OK &&
            giii_contrast_x100(t.color[GIII_TC_TEXT], t.color[GIII_TC_BACKGROUND]) < 450) {
            __builtin_trap();
        }
    } else {
        int16_t w, h;
        if (giii_bmp_size(data + 1, size - 1, &w, &h, why, sizeof(why)) == GIII_OK &&
            (size_t)w * (size_t)h <= 1024u * 1024u) {
            uint16_t *px = malloc((size_t)w * (size_t)h * 2u);
            if (px != NULL) {
                (void)giii_bmp_decode(data + 1, size - 1, px, (size_t)w * (size_t)h, &w, &h, why,
                                      sizeof(why));
                free(px);
            }
        }
    }
    return 0;
}
