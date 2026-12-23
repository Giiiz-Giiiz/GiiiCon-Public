/*
 * libFuzzer target: profile.json (#24). Whatever arrives, the parser stays in bounds, and a
 * profile it accepts never carries a secret or a protected key, and keeps its values in range.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "giii/settings.h"

static giii_settings_t *s;
static giii_set_profile_t *p;

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (s == NULL) {
        s = calloc(1, sizeof(*s));
        p = calloc(1, sizeof(*p));
        giii_settings_init(s, NULL, NULL);
        giii_settings_register_os(s);
    }
    char why[200];
    if (giii_settings_parse_profile(s, "dev.fuzz.p", (const char *)data, size, p, why,
                                    sizeof(why)) != GIII_OK) {
        return 0;
    }
    for (uint8_t i = 0; i < p->n; i++) {
        int k = giii_settings_find(s, p->items[i].key);
        if (k < 0 || (s->desc[k].flags & (GIII_SETF_SECRET | GIII_SETF_DEVICE_LOCAL)) ||
            strncmp(p->items[i].key, "perm.", 5) == 0) {
            __builtin_trap();
        }
        const giii_set_desc_t *d = &s->desc[k];
        if ((d->type == GIII_SET_INT || d->type == GIII_SET_ENUM) &&
            (p->items[i].v.i < d->min || p->items[i].v.i > d->max)) {
            __builtin_trap();
        }
    }
    giii_plan_t plan;
    giii_settings_plan(s, p, &plan);
    return 0;
}
