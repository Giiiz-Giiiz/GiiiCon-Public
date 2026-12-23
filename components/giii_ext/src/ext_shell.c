/* Settings > Extensions and the share chooser, over the registry (#25). */
#include "giii/ext_shell.h"

#include <stdio.h>
#include <string.h>

static bool nth_used(const giii_ext_registry_t *r, uint32_t i, giii_ext_handle_t *h)
{
    uint32_t k = 0;
    for (uint16_t j = 0; j < GIII_EXT_MAX; j++) {
        if (r->ext[j].used && k++ == i) {
            *h = (giii_ext_handle_t){j, r->ext[j].gen};
            return true;
        }
    }
    return false;
}

static const char *name_of(const giii_ext_t *e, uint8_t lang)
{
    const char *n = lang == GIII_LANG_EN ? e->name_en : e->name_ja;
    if (n[0] == '\0') {
        n = lang == GIII_LANG_EN ? e->name_ja : e->name_en;
    }
    return n[0] ? n : e->id;
}

bool giii_ext_sh_item(const giii_ext_registry_t *r, uint32_t i, uint8_t lang, giii_sh_ext_t *out,
                      giii_ext_handle_t *h)
{
    giii_ext_handle_t hh;
    if (!nth_used(r, i, &hh)) {
        return false;
    }
    const giii_ext_t *e = giii_ext_get(r, hh);
    memset(out, 0, sizeof(*out));
    (void)snprintf(out->name, sizeof(out->name), "%s", name_of(e, lang));
    (void)snprintf(out->point, sizeof(out->point), "%s", giii_ext_point(e->point)->id);
    (void)snprintf(out->pkg, sizeof(out->pkg), "%s", e->pkg);
    (void)snprintf(out->why, sizeof(out->why), "%s", e->why);
    out->enabled = !e->disabled;
    out->launcher = e->point == GIII_EP_LAUNCHER;
    out->page = e->point == GIII_EP_SETTINGS_PAGE;
    out->home_pos = -1; /* the widget host knows (giii_widgets_pos) */
    if (h != NULL) {
        *h = hh;
    }
    return true;
}

giii_err_t giii_ext_sh_toggle(giii_ext_registry_t *r, uint32_t i)
{
    giii_ext_handle_t h;
    if (!nth_used(r, i, &h)) {
        return GIII_ERR_NOT_FOUND;
    }
    return giii_ext_set_enabled(r, h, giii_ext_get(r, h)->disabled);
}

giii_err_t giii_ext_share_begin(const giii_ext_registry_t *r, giii_ext_share_t *s, uint32_t sender,
                                const char *action, const char *type, const char *data, size_t len,
                                uint8_t lang, char names[GIII_SH_CHOICES][48], uint8_t *n,
                                bool *ask, giii_ext_handle_t *to)
{
    *n = 0;
    *ask = false;
    if (s->pending) {
        return GIII_ERR_BUSY;
    }
    if (action == NULL || type == NULL || strlen(action) >= sizeof(s->action) ||
        strlen(type) >= sizeof(s->type) || len >= sizeof(s->data)) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(s, 0, sizeof(*s));
    s->sender = sender;
    s->point = strcmp(action, "giii.view") == 0 ? GIII_EP_FILE_VIEWER : GIII_EP_SHARE_TARGET;
    (void)snprintf(s->action, sizeof(s->action), "%s", action);
    (void)snprintf(s->type, sizeof(s->type), "%s", type);
    if (len > 0) {
        memcpy(s->data, data, len);
    }
    s->len = (uint16_t)len;
    s->n = giii_ext_candidates(r, s->point, type, s->cand, GIII_SH_CHOICES);
    if (s->n == 0) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_ext_handle_t d;
    if (giii_ext_default(r, type, &d) && giii_ext_get(r, d)->point == s->point) {
        *to = d;
        return GIII_OK;
    }
    for (uint8_t i = 0; i < s->n; i++) {
        (void)snprintf(names[i], 48, "%s", name_of(giii_ext_get(r, s->cand[i]), lang));
    }
    *n = s->n;
    *ask = true;
    s->pending = true;
    return GIII_OK;
}

giii_err_t giii_ext_share_answer(giii_ext_registry_t *r, giii_ext_share_t *s, int i, bool always,
                                 giii_ext_handle_t *to)
{
    if (!s->pending) {
        return GIII_ERR_INVALID_ARG;
    }
    s->pending = false;
    if (i < 0) {
        return GIII_ERR_CANCELLED;
    }
    if (i >= s->n || !giii_ext_valid(r, s->cand[i])) {
        return GIII_ERR_NOT_FOUND; /* removed while the owner was choosing */
    }
    *to = s->cand[i];
    if (always) {
        (void)giii_ext_set_default(r, s->type, *to);
    }
    return GIII_OK;
}
