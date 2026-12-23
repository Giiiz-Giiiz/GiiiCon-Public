#include "giii/settings_shell.h"

#include <stdio.h>
#include <string.h>

static const char *reason(uint8_t status, uint8_t lang)
{
    static const char *const ja[] = {"",
                                     "",
                                     "",
                                     "この OS にない設定",
                                     "この端末にない機能",
                                     "新しい OS 向け",
                                     "値が範囲の外",
                                     "入っていないパッケージ",
                                     "この端末だけの設定"};
    static const char *const en[] = {"",
                                     "",
                                     "",
                                     "not a setting of this OS",
                                     "this device lacks it",
                                     "made for a newer OS",
                                     "value out of range",
                                     "package not installed",
                                     "belongs to one device"};
    return status < sizeof(ja) / sizeof(ja[0]) ? (lang == GIII_LANG_EN ? en[status] : ja[status])
                                               : "?";
}

void giii_sset_plan_rows(const giii_settings_t *s, const giii_plan_t *plan, uint8_t lang,
                         giii_sh_plan_row_t *rows, uint8_t max, uint8_t *n)
{
    *n = 0;
    for (uint8_t i = 0; i < plan->n && *n < max; i++) {
        const giii_plan_row_t *p = &plan->rows[i];
        if (p->status == GIII_PLAN_SAME) {
            continue; /* nothing to tell */
        }
        giii_sh_plan_row_t *r = &rows[(*n)++];
        memset(r, 0, sizeof(*r));
        int idx = giii_settings_find(s, p->key);
        const char *label = p->label;
        if (idx >= 0 && lang == GIII_LANG_EN && s->desc[idx].label_en[0]) {
            label = s->desc[idx].label_en;
        }
        (void)snprintf(r->label, sizeof(r->label), "%s", label);
        (void)snprintf(r->from, sizeof(r->from), "%s", p->from);
        r->preview = p->preview;
        if (p->status == GIII_PLAN_CHANGE) {
            r->status = GIII_SH_PLAN_CHANGE;
            (void)snprintf(r->to, sizeof(r->to), "%s", p->to);
        } else if (p->status == GIII_PLAN_OVERRIDDEN) {
            r->status = GIII_SH_PLAN_YOURS;
            (void)snprintf(r->to, sizeof(r->to), "%s", p->to);
        } else {
            r->status = GIII_SH_PLAN_SKIPPED;
            (void)snprintf(r->to, sizeof(r->to), "%.40s", reason(p->status, lang));
        }
    }
}

static int32_t get_i(const giii_settings_t *s, const char *key, int32_t dflt)
{
    giii_set_val_t v;
    return giii_settings_get(s, key, &v, NULL) == GIII_OK ? v.i : dflt;
}

void giii_sset_prefs(const giii_settings_t *s, const giii_shell_prefs_t *base,
                     giii_shell_prefs_t *out)
{
    *out = *base;
    out->brightness = (uint8_t)get_i(s, "display.brightness", base->brightness);
    out->volume = (uint8_t)get_i(s, "sound.volume", base->volume);
    out->muted = get_i(s, "sound.muted", base->muted) != 0;
    out->scale = get_i(s, "display.large_text", base->scale == 2) ? 2 : 1;
    out->high_contrast = get_i(s, "display.high_contrast", base->high_contrast) != 0;
    out->reduced_motion = get_i(s, "display.reduced_motion", base->reduced_motion) != 0;
    out->left_handed = get_i(s, "input.left_handed", base->left_handed) != 0;
    out->controller_only = get_i(s, "input.controller_only", base->controller_only) != 0;
    out->lang = (uint8_t)get_i(s, "shell.language", base->lang);
    giii_set_val_t v;
    if (giii_settings_get(s, "shell.theme", &v, NULL) == GIII_OK) {
        (void)snprintf(out->theme, sizeof(out->theme), "%.64s", v.s);
    }
    if (giii_settings_get(s, "home.favorites", &v, NULL) == GIII_OK) {
        memset(out->favorites, 0, sizeof(out->favorites));
        const char *p = v.s;
        for (int i = 0; i < 6 && *p; i++) {
            const char *e = strchr(p, ',');
            size_t len = e != NULL ? (size_t)(e - p) : strlen(p);
            if (len < sizeof(out->favorites[i])) {
                memcpy(out->favorites[i], p, len);
                out->favorites[i][len] = '\0';
            }
            p = e != NULL ? e + 1 : p + len;
        }
    }
}

giii_err_t giii_sset_changed(giii_settings_t *s, const char *key, const char *value)
{
    int i = giii_settings_find(s, key);
    if (i < 0) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_set_val_t v;
    char why[96];
    giii_err_t e = giii_settings_parse_value(&s->desc[i], value, &v, why, sizeof(why));
    return e == GIII_OK ? giii_settings_set_user(s, key, &v, why, sizeof(why)) : e;
}
