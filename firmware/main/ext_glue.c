#include "ext_glue.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "giii/ext.h"
#include "giii/ext_shell.h"
#include "giii/pkg/pkgmgr.h"
#include "lua_glue.h"
#include "shell_glue.h"
#include "usb_glue.h"
#include "wasm_glue.h"

static const char *TAG = "giii.ext";

#define INBOX_MAX (64 * 1024) /* what a share may hand over in a save slot */
#define LAUNCHER_RETRY_US (2LL * 1000 * 1000)

/* One app started for a contribution. Its launch info stays allocated (the supervisor keeps
 * pointing at the desc after the app ended) and is reused for the next start. */
typedef struct {
    giii_owner_t owner;
    giii_ext_handle_t h;
    giii_launch_info_t *li;
    uint8_t *img;
    char entry[64];
    const char *actions[4];
    giii_canvas_t canvas;
    bool stopping; /* we stopped it: not a failure */
} run_t;

enum { RUN_LAUNCHER = GIII_WIDGETS_MAX, RUN_TARGET, RUN_COUNT };

typedef struct {
    char id[65];
    char dir[16];
} seen_t;

static struct {
    ext_glue_config_t cfg;
    giii_ext_registry_t reg;
    giii_widgets_t widgets;
    giii_ext_share_t share;
    run_t run[RUN_COUNT];
    seen_t seen[GIII_PKGDB_MAX];
    int64_t next_scan, launcher_retry;
    bool tell_reverted;
    char order[280]; /* home.widgets: packages whose widgets come first */
} *s;

static giii_pkgmgr_t *pm(void)
{
    giii_pkgmgr_t *m = usb_glue_pkgmgr();
    return m != NULL && m->db != NULL ? m : NULL;
}

/* --- the registry from the installed packages ----------------------------------------------------
 */

static void add_package(giii_pkgmgr_t *m, const giii_pkgrec_t *r)
{
    char path[200];
    (void)snprintf(path, sizeof(path), "/packages/%s/%s/contributes.json", r->id, r->dir);
    int fd = m->fs->open(m->fs->ctx, path, GIII_FS_READ);
    if (fd < 0) {
        giii_ext_remove_package(&s->reg, r->id); /* an update may have dropped them */
        return;
    }
    char *json =
        heap_caps_malloc_prefer(GIII_EXT_JSON_MAX + 1, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    long n = json != NULL ? m->fs->read(m->fs->ctx, fd, json, GIII_EXT_JSON_MAX + 1) : -1;
    (void)m->fs->close(m->fs->ctx, fd);
    char why[160] = "";
    giii_err_t e = n < 0 || n > GIII_EXT_JSON_MAX
                       ? GIII_ERR_INVALID_ARG
                       : giii_ext_add_package(&s->reg, r->id, json, (size_t)n, why, sizeof(why));
    heap_caps_free(json);
    if (e != GIII_OK || why[0]) {
        ESP_LOGW(TAG, "%s: contributions %s %s", r->id, giii_err_name(e), why);
    }
}

/* Installs, updates and removals since the last look: the registry follows the package DB. */
static void scan(void)
{
    giii_pkgmgr_t *m = pm();
    if (m == NULL) {
        return;
    }
    for (uint32_t k = 0; k < GIII_PKGDB_MAX; k++) {
        const giii_pkgrec_t *r = &m->db->recs[k];
        seen_t *was = &s->seen[k];
        bool same = r->used ? strcmp(was->id, r->id) == 0 && strcmp(was->dir, r->dir) == 0
                            : was->id[0] == '\0';
        if (same) {
            continue;
        }
        if (was->id[0]) {
            giii_ext_remove_package(&s->reg, was->id); /* gone, or replaced in this slot */
        }
        memset(was, 0, sizeof(*was));
        if (r->used) {
            add_package(m, r);
            (void)snprintf(was->id, sizeof(was->id), "%s", r->id);
            (void)snprintf(was->dir, sizeof(was->dir), "%s", r->dir);
        }
    }
}

/* --- starting the app of a contribution ------------------------------------------------------- */

static bool alive(giii_owner_t o)
{
    giii_app_instance_t *a = o != GIII_OWNER_NONE ? giii_sup_app(s->cfg.sup, o) : NULL;
    return a != NULL && (a->state == GIII_APP_FOREGROUND || a->state == GIII_APP_BACKGROUND ||
                         a->state == GIII_APP_SUSPENDED || a->state == GIII_APP_STARTING);
}

static giii_err_t start(run_t *r, giii_ext_handle_t h, bool foreground, char *why, size_t n)
{
    const giii_ext_t *e = giii_ext_get(&s->reg, h);
    giii_pkgmgr_t *m = pm();
    if (e == NULL || m == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (r->li == NULL) {
        r->li = heap_caps_malloc_prefer(sizeof(*r->li), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        if (r->li == NULL) {
            return GIII_ERR_NO_MEM;
        }
    }
    giii_err_t err = giii_pkgmgr_verify(m, e->pkg, why, n);
    if (err == GIII_OK) {
        err = giii_pkgmgr_launch_info(m, e->pkg, r->li, why, n);
    }
    if (err == GIII_OK && strcmp(r->li->manifest.runtime, "lua") != 0) {
        (void)snprintf(why, n, "contributions run as Lua apps");
        err = GIII_ERR_UNSUPPORTED;
    }
    uint8_t *img = NULL;
    size_t len = 0;
    if (err == GIII_OK) {
        err = lua_glue_bundle(m, r->li, &img, &len, why, n);
    }
    if (err != GIII_OK) {
        return err;
    }
    heap_caps_free(r->img);
    r->img = img;
    giii_app_desc_t *d = &r->li->desc;
    d->image = img;
    d->image_size = len;
    if (e->entry[0]) {
        (void)snprintf(r->entry, sizeof(r->entry), "%s", e->entry);
        d->entry = r->entry;
    }
    const giii_ext_point_info_t *info = giii_ext_point(e->point);
    d->permissions = giii_ext_allowed_perms(e->point, d->permissions);
    d->background = false;
    if (d->mem_request > info->mem_max) {
        d->mem_request = info->mem_max > d->mem_min ? info->mem_max : d->mem_min;
    }
    /* the actions its contributions take, besides those of its manifest */
    int k = 0;
    giii_ext_handle_t c;
    static const uint8_t pts[] = {GIII_EP_FILE_VIEWER, GIII_EP_SHARE_TARGET};
    static const char *const acts[] = {"giii.view", "giii.share"};
    for (int p = 0; p < 2; p++) {
        for (uint32_t i = 0; k < 3 && giii_ext_nth(&s->reg, pts[p], i, true, &c); i++) {
            if (strcmp(giii_ext_get(&s->reg, c)->pkg, e->pkg) == 0) {
                r->actions[k++] = acts[p];
                break;
            }
        }
    }
    r->actions[k] = NULL;
    if (k > 0) {
        d->intent_actions = r->actions;
    }
    r->h = h;
    r->stopping = false;
    err = giii_sup_launch(s->cfg.sup, d, foreground, &r->owner, why, n);
    if (err == GIII_ERR_EXISTS) {
        err = GIII_OK; /* already running (one instance per package): brought to the front */
    }
    return err;
}

static void stop(run_t *r)
{
    if (alive(r->owner)) {
        r->stopping = true;
        (void)giii_sup_stop(s->cfg.sup, r->owner, GIII_OK);
    }
}

/* --- the widget host's ops ------------------------------------------------------------------- */

static giii_err_t w_start(void *ctx, giii_ext_handle_t h, uint16_t *px, int16_t w, int16_t hgt,
                          uint32_t *owner)
{
    (void)ctx;
    run_t *r = NULL;
    for (int i = 0; i < GIII_WIDGETS_MAX && r == NULL; i++) {
        r = !alive(s->run[i].owner) ? &s->run[i] : NULL;
    }
    if (r == NULL) {
        return GIII_ERR_NO_SPACE;
    }
    if (r->li == NULL) {
        r->li = heap_caps_malloc_prefer(sizeof(*r->li), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        if (r->li == NULL) {
            return GIII_ERR_NO_MEM;
        }
    }
    /* the surface is known before the app runs a line, so its first frame lands there */
    giii_canvas_init(&r->canvas, px, w, hgt, w);
    wasm_glue_set_surface(&r->li->desc, &r->canvas);
    char why[160] = "";
    giii_err_t err = start(r, h, false, why, sizeof(why));
    if (err != GIII_OK) {
        wasm_glue_set_surface(&r->li->desc, NULL);
        ESP_LOGW(TAG, "widget: %s (%s)", giii_err_name(err), why);
        return err;
    }
    *owner = r->owner;
    return GIII_OK;
}

static run_t *run_of(uint32_t owner)
{
    for (int i = 0; i < RUN_COUNT; i++) {
        if (s->run[i].owner == owner && s->run[i].li != NULL) {
            return &s->run[i];
        }
    }
    return NULL;
}

static void w_stop(void *ctx, uint32_t owner)
{
    (void)ctx;
    run_t *r = run_of(owner);
    if (r != NULL) {
        stop(r);
        wasm_glue_set_surface(&r->li->desc, NULL); /* its pixels go with the widget host */
    }
}

static giii_err_t w_post(void *ctx, uint32_t owner, uint16_t type, int32_t a, int32_t b)
{
    (void)ctx;
    giii_event_t ev = {.type = type, .a = a, .b = b};
    return giii_sup_post(s->cfg.sup, (giii_owner_t)owner, &ev);
}

static bool w_alive(void *ctx, uint32_t owner, char *why, size_t n)
{
    (void)ctx;
    if (alive((giii_owner_t)owner)) {
        return true;
    }
    giii_app_instance_t *a = giii_sup_app(s->cfg.sup, (giii_owner_t)owner);
    (void)snprintf(why, n, "%s", a != NULL ? giii_err_name(a->exit_reason) : "gone");
    run_t *r = run_of(owner);
    if (r != NULL) {
        wasm_glue_set_surface(&r->li->desc, NULL);
    }
    return false;
}

/* --- shell ops ------------------------------------------------------------------------------ */

static uint8_t lang(void)
{
    return shell_glue_lang();
}

static bool sh_widget(void *ctx, uint8_t i, giii_shell_image_t *out)
{
    (void)ctx;
    if (i >= s->widgets.n || s->widgets.slot[i].px == NULL) {
        return false;
    }
    const giii_widget_slot_t *w = &s->widgets.slot[i];
    *out = (giii_shell_image_t){w->px, w->w, w->hgt};
    return true;
}

static void sh_widget_tap(void *ctx, uint8_t i, int16_t x, int16_t y)
{
    (void)ctx;
    (void)giii_widgets_tap(&s->widgets, i, x, y);
}

static void sh_home_visible(void *ctx, bool on)
{
    (void)ctx;
    (void)on; /* ext_glue_poll follows the shell's screen */
}

static bool sh_ext_item(void *ctx, uint32_t i, giii_sh_ext_t *out)
{
    (void)ctx;
    giii_ext_handle_t h;
    if (!giii_ext_sh_item(&s->reg, i, lang(), out, &h)) {
        return false;
    }
    out->home_pos = (int8_t)giii_widgets_pos(&s->widgets, h);
    return true;
}

static int sh_ext_toggle(void *ctx, uint32_t i)
{
    (void)ctx;
    return giii_ext_sh_toggle(&s->reg, i);
}

static int sh_ext_open(void *ctx, uint32_t i)
{
    (void)ctx;
    giii_ext_handle_t h;
    giii_sh_ext_t e;
    if (!giii_ext_sh_item(&s->reg, i, lang(), &e, &h)) {
        return GIII_ERR_NOT_FOUND;
    }
    char why[160] = "";
    stop(&s->run[RUN_TARGET]);
    giii_err_t err = start(&s->run[RUN_TARGET], h, true, why, sizeof(why));
    if (err != GIII_OK) {
        ESP_LOGW(TAG, "settings page of %s: %s (%s)", e.pkg, giii_err_name(err), why);
    }
    return err;
}

static int sh_launcher_try(void *ctx, uint32_t i)
{
    (void)ctx;
    giii_ext_handle_t h;
    giii_sh_ext_t e;
    if (s->cfg.safe_mode) {
        return GIII_ERR_UNAVAILABLE;
    }
    if (!giii_ext_sh_item(&s->reg, i, lang(), &e, &h)) {
        return GIII_ERR_NOT_FOUND;
    }
    s->launcher_retry = 0;
    return giii_ext_launcher_try(&s->reg, h, esp_timer_get_time());
}

static int sh_launcher_end(void *ctx, bool keep)
{
    (void)ctx;
    if (keep) {
        return giii_ext_launcher_keep(&s->reg);
    }
    stop(&s->run[RUN_LAUNCHER]);
    giii_ext_launcher_off(&s->reg, "");
    return GIII_OK;
}

static bool sh_launcher_trial(void *ctx)
{
    (void)ctx;
    return s->reg.prefs.launcher_pending[0] != '\0';
}

static void deliver(giii_ext_handle_t to)
{
    run_t *r = &s->run[RUN_TARGET];
    char why[160] = "";
    giii_err_t err = start(r, to, true, why, sizeof(why));
    const char *data = s->share.data;
    uint16_t len = s->share.len;
    if (err == GIII_OK && strcmp(s->share.type, "text/plain") != 0 && len > 0) {
        /* a file: the sender's save slot, copied into the target's own "inbox" slot */
        const giii_lua_host_t *lh = lua_glue_host();
        uint8_t *buf =
            heap_caps_malloc_prefer(INBOX_MAX, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        size_t n = 0;
        err = buf == NULL ? GIII_ERR_NO_MEM
                          : lh->save_read(lh->ctx, (giii_owner_t)s->share.sender, s->share.data,
                                          buf, INBOX_MAX, &n);
        if (err == GIII_OK) {
            err = lh->save_write(lh->ctx, r->owner, "inbox", buf, n);
        }
        heap_caps_free(buf);
        data = "inbox";
        len = 5;
    }
    if (err == GIII_OK) {
        err = giii_sup_send_intent(s->cfg.sup, (giii_owner_t)s->share.sender, r->owner,
                                   s->share.action, s->share.type, data, len, 10LL * 1000 * 1000);
    }
    if (err != GIII_OK) {
        ESP_LOGW(TAG, "share %s to %u: %s %s", s->share.type, (unsigned)r->owner,
                 giii_err_name(err), why);
        shell_glue_notify(err, s->share.type);
    }
}

static void sh_chosen(void *ctx, int i, bool always)
{
    (void)ctx;
    giii_ext_handle_t to;
    if (giii_ext_share_answer(&s->reg, &s->share, i, always, &to) == GIII_OK) {
        deliver(to);
    }
}

void ext_glue_shell_ops(giii_shell_ops_t *ops)
{
    if (s == NULL) {
        return;
    }
    ops->widget = sh_widget;
    ops->widget_tap = sh_widget_tap;
    ops->home_visible = sh_home_visible;
    ops->ext_item = sh_ext_item;
    ops->ext_toggle = sh_ext_toggle;
    ops->ext_open = sh_ext_open;
    ops->launcher_try = sh_launcher_try;
    ops->launcher_end = sh_launcher_end;
    ops->launcher_trial = sh_launcher_trial;
    ops->chosen = sh_chosen;
}

void ext_glue_widget_order(const char *pkgs)
{
    if (s == NULL || strcmp(s->order, pkgs) == 0) {
        return;
    }
    (void)snprintf(s->order, sizeof(s->order), "%s", pkgs);
    if (!s->cfg.safe_mode) {
        giii_widgets_order(&s->widgets, s->order);
    }
}

giii_err_t ext_glue_widget_up(uint32_t i, char *pkgs, size_t cap)
{
    giii_ext_handle_t h;
    giii_sh_ext_t e;
    if (s == NULL || !giii_ext_sh_item(&s->reg, i, lang(), &e, &h)) {
        return GIII_ERR_NOT_FOUND;
    }
    return giii_widgets_up(&s->widgets, h, pkgs, cap);
}

/* --- shares from apps ------------------------------------------------------------------------ */

giii_err_t ext_glue_share(giii_owner_t from, const char *action, const char *type, const char *data,
                          size_t len)
{
    if (s == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    run_t *l = &s->run[RUN_LAUNCHER];
    if (strcmp(action, "giii.shell") == 0 || strcmp(action, "giii.launch") == 0) {
        /* only the replacement Home asks the OS to open its screens and apps */
        if (from != l->owner || !alive(from)) {
            return GIII_ERR_DENIED;
        }
        if (strcmp(action, "giii.launch") == 0 && strncmp(type, "app/", 4) == 0) {
            return shell_glue_launch(type + 4);
        }
        static const struct {
            const char *name;
            uint8_t scr;
        } k[] = {{"screen/library", GIII_SCR_LIBRARY},
                 {"screen/catalog", GIII_SCR_CATALOG},
                 {"screen/settings", GIII_SCR_SETTINGS}};
        for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
            if (strcmp(type, k[i].name) == 0) {
                stop(l); /* the built-in shell takes the screen; Home brings it back */
                shell_glue_open(k[i].scr);
                return GIII_OK;
            }
        }
        return GIII_ERR_INVALID_ARG;
    }
    char names[GIII_SH_CHOICES][48];
    uint8_t n = 0;
    bool ask = false;
    giii_ext_handle_t to;
    giii_err_t err = giii_ext_share_begin(&s->reg, &s->share, from, action, type, data, len, lang(),
                                          names, &n, &ask, &to);
    if (err != GIII_OK) {
        return err;
    }
    if (ask) {
        shell_glue_choose(type, (const char(*)[48])names, n); /* the answer: sh_chosen */
    } else {
        deliver(to); /* the owner's default for this type */
    }
    return GIII_OK;
}

/* --- lifecycle ----------------------------------------------------------------------------------
 */

void ext_glue_start(const ext_glue_config_t *cfg)
{
    s = heap_caps_calloc_prefer(1, sizeof(*s), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s == NULL) {
        ESP_LOGE(TAG, "no memory for extensions: they are off");
        return;
    }
    s->cfg = *cfg;
    giii_ext_init(&s->reg, cfg->saves, cfg->safe_mode);
    bool reverted = false;
    giii_err_t e = giii_ext_load(&s->reg, &reverted);
    scan();
    static const giii_widget_ops_t wops = {w_start, w_stop, w_post, w_alive, NULL};
    giii_widgets_init(&s->widgets, &s->reg, &wops);
    if (!cfg->safe_mode) {
        giii_widgets_order(&s->widgets, s->order);
    }
    uint32_t n = 0;
    for (uint16_t i = 0; i < GIII_EXT_MAX; i++) {
        n += s->reg.ext[i].used ? 1 : 0;
    }
    ESP_LOGI(TAG, "extensions: %u contribution(s), %u widget(s) (%s)%s%s", (unsigned)n,
             (unsigned)s->widgets.n, giii_err_name(e),
             reverted ? "; a Home screen on trial was undone" : "",
             cfg->safe_mode ? "; safe mode: none run" : "");
    s->tell_reverted = reverted; /* the shell starts after this: told on the first poll */
}

void ext_glue_home(void)
{
    if (s != NULL) {
        stop(&s->run[RUN_LAUNCHER]); /* HOME always reaches the built-in shell */
    }
}

static void poll_launcher(int64_t now_us, bool at_home)
{
    run_t *l = &s->run[RUN_LAUNCHER];
    giii_ext_handle_t h;
    bool want = giii_ext_launcher(&s->reg, &h);
    if (l->owner != GIII_OWNER_NONE && !alive(l->owner)) {
        giii_app_instance_t *a = giii_sup_app(s->cfg.sup, l->owner);
        if (!l->stopping && want) {
            /* it crashed, ran out of budget or quit: the built-in Home takes over for good */
            char why[64];
            (void)snprintf(why, sizeof(why), "%s",
                           a != NULL ? giii_err_name(a->exit_reason) : "stopped");
            giii_ext_failed(&s->reg, h, why);
            giii_ext_launcher_off(&s->reg, why);
            shell_glue_notify(GIII_ERR_STATE, "launcher");
            ESP_LOGW(TAG, "replacement Home ended (%s): built-in Home", why);
            want = false;
        }
        l->owner = GIII_OWNER_NONE;
    }
    if (!want || !at_home || s->cfg.safe_mode || now_us < s->launcher_retry) {
        return;
    }
    char why[160] = "";
    giii_err_t err = start(l, h, true, why, sizeof(why));
    if (err != GIII_OK) {
        ESP_LOGW(TAG, "replacement Home: %s (%s)", giii_err_name(err), why);
        giii_ext_failed(&s->reg, h, why);
        s->launcher_retry = now_us + LAUNCHER_RETRY_US;
        if (!giii_ext_valid(&s->reg, h) || giii_ext_get(&s->reg, h)->disabled) {
            giii_ext_launcher_off(&s->reg, why);
            shell_glue_notify(err, "launcher");
        }
    }
}

void ext_glue_poll(int64_t now_us, bool at_home)
{
    if (s == NULL) {
        return;
    }
    if (s->tell_reverted) {
        s->tell_reverted = false;
        shell_glue_notify(GIII_OK, "launcher");
    }
    if (now_us >= s->next_scan) {
        s->next_scan = now_us + 1000000; /* a package went in or out: follow it */
        scan();
    }
    (void)giii_ext_tick(&s->reg, now_us); /* a Home trial not kept in time */
    if (!s->cfg.safe_mode) {
        if (s->widgets.reg_gen != s->reg.generation) {
            giii_widgets_order(&s->widgets, s->order); /* installed, updated, removed, toggled */
        }
        giii_widgets_visible(&s->widgets, at_home, now_us);
        giii_widgets_tick(&s->widgets, now_us);
    }
    poll_launcher(now_us, at_home);
}
