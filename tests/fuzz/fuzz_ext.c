/*
 * libFuzzer target: contributes.json (#25). Whatever a package declares, what the registry
 * accepts stays within the extension points' contracts, and lookups stay inside the registry.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "giii/ext.h"

static giii_ext_registry_t reg;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    giii_ext_init(&reg, NULL, false);
    char why[200];
    if (giii_ext_add_package(&reg, "dev.fuzz.pkg", (const char *)data, size, why, sizeof(why)) !=
        GIII_OK) {
        return 0;
    }
    for (uint16_t i = 0; i < GIII_EXT_MAX; i++) {
        const giii_ext_t *e = &reg.ext[i];
        if (!e->used) {
            continue;
        }
        const giii_ext_point_info_t *p = giii_ext_point(e->point);
        if (p == NULL || e->id[0] == '\0' || e->ntypes > GIII_EXT_TYPES ||
            strcmp(e->pkg, "dev.fuzz.pkg") != 0) {
            __builtin_trap();
        }
        if (e->point == GIII_EP_HOME_WIDGET &&
            (e->w < 1 || e->w > 2 || e->h != 1 || e->fps < 1 || e->fps > p->fps_max)) {
            __builtin_trap();
        }
        if (e->point == GIII_EP_BACKGROUND_JOB && (e->every_s < 300 || e->every_s > 86400)) {
            __builtin_trap();
        }
        if (strstr(e->entry, "..") != NULL || e->entry[0] == '/') {
            __builtin_trap(); /* an entry stays inside the package */
        }
    }
    giii_ext_handle_t c[GIII_EXT_MAX];
    (void)giii_ext_candidates(&reg, GIII_EP_SHARE_TARGET, "image/bmp", c, GIII_EXT_MAX);
    giii_ext_remove_package(&reg, "dev.fuzz.pkg");
    giii_ext_handle_t h;
    if (giii_ext_nth(&reg, GIII_EP_HOME_WIDGET, 0, false, &h)) {
        __builtin_trap(); /* uninstall leaves nothing */
    }
    return 0;
}
