#include <stdio.h>
#include <string.h>

#include "giii/gfx/display_fake.h"

static giii_err_t fake_flush(void *ctx, giii_rect_t r, const uint16_t *px)
{
    giii_display_fake_t *f = ctx;
    for (int y = 0; y < r.h; y++) {
        memcpy(f->fb + (size_t)(r.y + y) * (size_t)f->disp.w + r.x, px + (size_t)y * (size_t)r.w,
               (size_t)r.w * sizeof(uint16_t));
    }
    f->flushes++;
    f->pixels += (uint64_t)(r.w * r.h);
    f->last = r;
    return GIII_OK;
}

giii_err_t giii_display_fake_init(giii_display_fake_t *f, uint16_t *fb, int16_t w, int16_t h)
{
    memset(f, 0, sizeof(*f));
    f->fb = fb;
    f->disp = (giii_display_t){.w = w, .h = h, .flush = fake_flush, .ctx = f};
    memset(fb, 0, (size_t)w * (size_t)h * sizeof(uint16_t));
    return GIII_OK;
}

giii_err_t giii_display_fake_ppm(const giii_display_fake_t *f, const char *path)
{
    FILE *out = fopen(path, "wb");
    if (out == NULL) {
        return GIII_ERR_IO;
    }
    bool ok = fprintf(out, "P6\n%d %d\n255\n", f->disp.w, f->disp.h) > 0;
    for (int i = 0; i < f->disp.w * f->disp.h; i++) {
        uint16_t p = f->fb[i];
        uint8_t rgb[3] = {(uint8_t)((p >> 8) & 0xF8), (uint8_t)((p >> 3) & 0xFC),
                          (uint8_t)((p << 3) & 0xF8)};
        ok = ok && fwrite(rgb, 1, 3, out) == 3;
    }
    ok = fclose(out) == 0 && ok;
    return ok ? GIII_OK : GIII_ERR_IO;
}
