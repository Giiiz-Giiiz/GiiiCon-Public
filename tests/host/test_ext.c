/*
 * Extension points (#25) with the real supervisor and Lua runtime running the samples in
 * examples/extensions: widgets on Home (rates, suspend, taps, failures, OOM, event floods),
 * updates and removal without stale callbacks, intents to viewers / share targets, and the
 * replacement launcher's trial and fall back to the built-in shell.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/core/supervisor.h"
#include "giii/ext.h"
#include "giii/ext_shell.h"
#include "giii/gfx/font.h"
#include "giii/lua/runtime.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii/storage/memfs.h"
#include "giii_test.h"

#ifndef GIII_EXAMPLES
#define GIII_EXAMPLES "examples"
#endif

static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        *len = 0;
        return NULL;
    }
    (void)fseek(f, 0, SEEK_END);
    long n = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    *len = b != NULL ? fread(b, 1, (size_t)n, f) : 0;
    (void)fclose(f);
    if (b != NULL) {
        b[*len] = '\0';
    }
    return b;
}

/* --- a device: supervisor, Lua, per-app surfaces and saves --------------------------------------
 */

#define MAX_APPS 8

static giii_platform_fake_t fake;
static giii_platform_t plat;
static giii_supervisor_t sup;
static giii_app_instance_t apps[MAX_APPS];
static giii_lua_runtime_t rt;
static uint16_t screen_px[320 * 240];
static giii_canvas_t screen;
static int64_t now = 1000000;

static struct {
    bool used;
    giii_owner_t owner;
    giii_canvas_t canvas;
    int presents;
} surf[MAX_APPS];

static struct {
    giii_owner_t owner;
    char slot[32];
    char *data;
    size_t len;
} saves[16];

static struct {
    giii_owner_t from;
    char action[32], type[32], data[257];
    int n;
} shared;

static giii_feature_status_t feature(void *ctx, giii_owner_t o, const char *name)
{
    (void)ctx;
    (void)o;
    (void)name;
    return GIII_FEATURE_SUPPORTED;
}

static void hlog(void *ctx, giii_owner_t o, int level, const char *msg, size_t len)
{
    (void)ctx;
    (void)o;
    (void)level;
    (void)msg;
    (void)len;
}

static giii_canvas_t *surface(void *ctx, giii_owner_t o)
{
    (void)ctx;
    for (int i = 0; i < MAX_APPS; i++) {
        if (surf[i].used && surf[i].owner == o) {
            return &surf[i].canvas; /* a widget's own surface */
        }
    }
    return &screen;
}

static void present(void *ctx, giii_owner_t o, giii_rect_t r)
{
    (void)ctx;
    (void)r;
    for (int i = 0; i < MAX_APPS; i++) {
        if (surf[i].used && surf[i].owner == o) {
            surf[i].presents++;
        }
    }
}

static int64_t clock_us(void *ctx)
{
    (void)ctx;
    return now;
}

static giii_err_t save_read(void *ctx, giii_owner_t o, const char *slot, void *buf, size_t cap,
                            size_t *len)
{
    (void)ctx;
    for (int i = 0; i < 16; i++) {
        if (saves[i].owner == o && strcmp(saves[i].slot, slot) == 0) {
            if (saves[i].len > cap) {
                return GIII_ERR_OVERFLOW;
            }
            memcpy(buf, saves[i].data, saves[i].len);
            *len = saves[i].len;
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

static giii_err_t save_write(void *ctx, giii_owner_t o, const char *slot, const void *buf,
                             size_t len)
{
    (void)ctx;
    for (int i = 0; i < 16; i++) {
        if (saves[i].owner == 0 || (saves[i].owner == o && strcmp(saves[i].slot, slot) == 0)) {
            free(saves[i].data);
            saves[i].data = malloc(len + 1);
            memcpy(saves[i].data, buf, len);
            saves[i].len = len;
            saves[i].owner = o;
            (void)snprintf(saves[i].slot, sizeof(saves[i].slot), "%s", slot);
            return GIII_OK;
        }
    }
    return GIII_ERR_NO_SPACE;
}

static giii_err_t share(void *ctx, giii_owner_t o, const char *action, const char *type,
                        const char *data, size_t len)
{
    (void)ctx;
    shared.from = o;
    (void)snprintf(shared.action, sizeof(shared.action), "%s", action);
    (void)snprintf(shared.type, sizeof(shared.type), "%s", type);
    (void)snprintf(shared.data, sizeof(shared.data), "%.*s", (int)len, data);
    shared.n++;
    return GIII_OK;
}

static giii_err_t pcm_open(void *ctx, giii_owner_t o, uint32_t rate, uint8_t ch, void **stream)
{
    (void)ctx;
    (void)o;
    (void)rate;
    (void)ch;
    *stream = &shared;
    return GIII_OK;
}

static giii_err_t pcm_write(void *ctx, void *stream, const int16_t *pcm, uint32_t frames,
                            uint32_t *accepted)
{
    (void)ctx;
    (void)stream;
    (void)pcm;
    *accepted = frames;
    return GIII_OK;
}

static void pcm_close(void *ctx, void *stream)
{
    (void)ctx;
    (void)stream;
}

static giii_wasm_host_t apphost = {.feature = feature,
                                   .log = hlog,
                                   .surface = surface,
                                   .present = present,
                                   .pcm_open = pcm_open,
                                   .pcm_write = pcm_write,
                                   .pcm_close = pcm_close};
static giii_lua_host_t host = {
    .app = &apphost, .save_read = save_read, .save_write = save_write, .share = share};

static void run(int rounds)
{
    for (int i = 0; i < rounds; i++) {
        giii_sup_tick(&sup);
    }
}

static void device(void)
{
    if (sup.apps != NULL) {
        for (uint16_t i = 0; i < MAX_APPS; i++) {
            if (apps[i].used && apps[i].state != GIII_APP_STOPPED &&
                apps[i].state != GIII_APP_FAILED) {
                (void)giii_sup_stop(&sup, apps[i].id, GIII_OK);
            }
        }
        for (int i = 0; i < 8; i++) {
            now += 2000000;
            run(1);
        }
    }
    for (int i = 0; i < 16; i++) {
        free(saves[i].data);
    }
    memset(saves, 0, sizeof(saves));
    memset(surf, 0, sizeof(surf));
    memset(&shared, 0, sizeof(shared));
    giii_platform_fake_init(&fake, &plat);
    giii_supervisor_config_t cfg = {.platform = &plat,
                                    .max_apps = MAX_APPS,
                                    .mem_pool_bytes = 8u << 20,
                                    .stop_deadline_us = 1000000,
                                    .events_per_round = 8};
    CHECK(giii_sup_init(&sup, &cfg, apps) == GIII_OK);
    apphost.font = giii_font_builtin();
    giii_canvas_init(&screen, screen_px, 320, 240, 320);
    CHECK(giii_lua_runtime_init(&rt, &sup, &host) == GIII_OK);
    rt.now_us = clock_us;
    rt.steps_per_event = 200000;
    CHECK(giii_sup_add_runtime(&sup, &rt.runtime) == GIII_OK);
}

/* --- packages: the sample directories, or inline sources ---------------------------------------
 */

typedef struct {
    char id[65];
    char entry[64];
    uint8_t *img;
    size_t len;
    const char *actions[4];
    giii_app_desc_t desc;
} pkg_t;

static pkg_t pkgs[8];
static int npkgs;

static pkg_t *pkg_of(const char *id)
{
    for (int i = 0; i < npkgs; i++) {
        if (strcmp(pkgs[i].id, id) == 0) {
            return &pkgs[i];
        }
    }
    return NULL;
}

/* bundle one Lua source as the package's entry */
static pkg_t *add_pkg(const char *id, const char *entry, const char *src)
{
    pkg_t *p = pkg_of(id);
    if (p == NULL) {
        p = &pkgs[npkgs++];
    }
    free(p->img);
    memset(p, 0, sizeof(*p));
    (void)snprintf(p->id, sizeof(p->id), "%s", id);
    (void)snprintf(p->entry, sizeof(p->entry), "%s", entry);
    size_t cap = strlen(src) + 256, off;
    p->img = malloc(cap);
    CHECK(giii_lua_bundle_begin(p->img, cap, &off));
    CHECK(giii_lua_bundle_add(p->img, cap, &off, entry, src, strlen(src)));
    p->len = off;
    return p;
}

static giii_ext_registry_t reg;

static void install_sample(const char *dir, const char *id, const char *entry)
{
    char path[512];
    size_t n;
    (void)snprintf(path, sizeof(path), "%s/extensions/%s/%s", GIII_EXAMPLES, dir, entry);
    char *src = slurp(path, &n);
    CHECK(src != NULL);
    add_pkg(id, entry, src != NULL ? src : "");
    free(src);
    (void)snprintf(path, sizeof(path), "%s/extensions/%s/contributes.json", GIII_EXAMPLES, dir);
    char *json = slurp(path, &n);
    char why[200] = "";
    CHECK(json != NULL && giii_ext_add_package(&reg, id, json, n, why, sizeof(why)) == GIII_OK);
    if (why[0]) {
        fprintf(stderr, "  %s: %s\n", dir, why);
    }
    free(json);
}

static giii_owner_t launch(pkg_t *p, uint8_t point, uint32_t mem)
{
    /* the actions its contributions accept */
    int n = 0;
    giii_ext_handle_t h;
    for (uint32_t i = 0; giii_ext_nth(&reg, GIII_EP_FILE_VIEWER, i, true, &h); i++) {
        if (strcmp(giii_ext_get(&reg, h)->pkg, p->id) == 0 && n < 3) {
            p->actions[n++] = "giii.view";
        }
    }
    for (uint32_t i = 0; giii_ext_nth(&reg, GIII_EP_SHARE_TARGET, i, true, &h); i++) {
        if (strcmp(giii_ext_get(&reg, h)->pkg, p->id) == 0 && n < 3) {
            p->actions[n++] = "giii.share";
        }
    }
    p->actions[n] = NULL;
    const giii_ext_point_info_t *info = giii_ext_point(point);
    p->desc = (giii_app_desc_t){.id = p->id,
                                .sdk_min = GIII_SDK_VERSION,
                                .runtime = "lua",
                                .entry = p->entry,
                                .mem_request = mem ? mem : info->mem_max,
                                .mem_min = 16384,
                                .image = p->img,
                                .image_size = p->len,
                                .intent_actions = p->actions};
    giii_owner_t id = GIII_OWNER_NONE;
    char why[200];
    if (giii_sup_launch(&sup, &p->desc, point != GIII_EP_HOME_WIDGET, &id, why, sizeof(why)) !=
        GIII_OK) {
        fprintf(stderr, "  launch %s: %s\n", p->id, why);
        return GIII_OWNER_NONE;
    }
    run(3);
    return id;
}

/* --- the widget host's ops (what the firmware glue does) ----------------------------------------
 */

static int starts;

static giii_err_t w_start(void *ctx, giii_ext_handle_t h, uint16_t *px, int16_t w, int16_t hgt,
                          uint32_t *owner)
{
    (void)ctx;
    const giii_ext_t *e = giii_ext_get(&reg, h);
    pkg_t *p = e != NULL ? pkg_of(e->pkg) : NULL;
    if (p == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    /* the surface is known before the app starts, so its first frame lands there */
    int slot = -1;
    for (int i = 0; i < MAX_APPS && slot < 0; i++) {
        slot = !surf[i].used ? i : -1;
    }
    if (slot < 0) {
        return GIII_ERR_NO_SPACE;
    }
    surf[slot].used = true;
    surf[slot].owner = GIII_OWNER_NONE;
    surf[slot].presents = 0;
    giii_canvas_init(&surf[slot].canvas, px, w, hgt, w);
    /* the next owner id the supervisor will hand out is not known: map it after launch */
    giii_owner_t id = launch(p, GIII_EP_HOME_WIDGET, 131072);
    if (id == GIII_OWNER_NONE) {
        surf[slot].used = false;
        return GIII_ERR_UNAVAILABLE;
    }
    surf[slot].owner = id;
    *owner = id;
    starts++;
    giii_event_t ev = {.type = GIII_EVT_TICK, .t_us = now};
    (void)giii_sup_post(&sup, id, &ev); /* first frame into its own surface */
    run(2);
    return GIII_OK;
}

static void w_stop(void *ctx, uint32_t owner)
{
    (void)ctx;
    (void)giii_sup_stop(&sup, (giii_owner_t)owner, GIII_OK);
    for (int i = 0; i < 4; i++) {
        now += 600000;
        run(1);
    }
    for (int i = 0; i < MAX_APPS; i++) {
        if (surf[i].used && surf[i].owner == owner) {
            surf[i].used = false;
        }
    }
}

static giii_err_t w_post(void *ctx, uint32_t owner, uint16_t type, int32_t a, int32_t b)
{
    (void)ctx;
    giii_event_t ev = {.type = type, .a = a, .b = b, .t_us = now};
    return giii_sup_post(&sup, (giii_owner_t)owner, &ev);
}

static bool w_alive(void *ctx, uint32_t owner, char *why, size_t n)
{
    (void)ctx;
    giii_app_instance_t *a = giii_sup_app(&sup, (giii_owner_t)owner);
    bool up = a != NULL && (a->state == GIII_APP_FOREGROUND || a->state == GIII_APP_BACKGROUND ||
                            a->state == GIII_APP_SUSPENDED);
    if (!up) {
        (void)snprintf(why, n, "%s", a != NULL ? giii_err_name(a->exit_reason) : "gone");
        for (int i = 0; i < MAX_APPS; i++) {
            if (surf[i].used && surf[i].owner == owner) {
                surf[i].used = false;
            }
        }
    }
    return up;
}

static const giii_widget_ops_t wops = {w_start, w_stop, w_post, w_alive, NULL};
static giii_widgets_t widgets;

static void step(int64_t us)
{
    for (int64_t t = 0; t < us; t += 100000) {
        now += 100000;
        giii_widgets_tick(&widgets, now);
        run(2);
    }
}

static int presents_of(uint32_t owner)
{
    for (int i = 0; i < MAX_APPS; i++) {
        if (surf[i].used && surf[i].owner == owner) {
            return surf[i].presents;
        }
    }
    return -1;
}

static bool any_pixel(const uint16_t *px, int n)
{
    for (int i = 0; i < n; i++) {
        if (px[i] != 0) {
            return true;
        }
    }
    return false;
}

/* --- tests ---------------------------------------------------------------------------------------
 */

static void fresh(void)
{
    giii_widgets_stop_all(&widgets);
    device();
    for (int i = 0; i < npkgs; i++) {
        free(pkgs[i].img);
    }
    memset(pkgs, 0, sizeof(pkgs));
    npkgs = 0;
    giii_ext_init(&reg, NULL, false);
    giii_widgets_init(&widgets, &reg, &wops);
    starts = 0;
}

static void test_contributions_parse(void)
{
    fresh();
    install_sample("pet", "dev.giiicon.ext.pet", "widget.lua");
    install_sample("music", "dev.giiicon.ext.music", "widget.lua");
    install_sample("launcher", "dev.giiicon.ext.launcher", "main.lua");
    install_sample("viewer", "dev.giiicon.ext.viewer", "main.lua");
    giii_ext_handle_t h;
    int widgets_n = 0;
    while (giii_ext_nth(&reg, GIII_EP_HOME_WIDGET, (uint32_t)widgets_n, true, &h)) {
        widgets_n++;
    }
    CHECK(widgets_n == 2);
    CHECK(giii_ext_nth(&reg, GIII_EP_LAUNCHER, 0, true, &h));
    CHECK(giii_ext_get(&reg, h)->name_ja[0] != '\0');
    char why[200];
    static const struct {
        const char *json;
        giii_err_t err;
        const char *msg;
    } bad[] = {
        {"{\"schema\":1,\"contributes\":[{\"point\":\"home.teleport\",\"id\":\"x\"}]}",
         GIII_ERR_INVALID_ARG, "no extension point"},
        {"{\"schema\":1,\"contributes\":[{\"point\":\"home.widget\",\"id\":\"x\",\"api\":2}]}",
         GIII_ERR_INCOMPATIBLE, "update the OS"},
        {"{\"schema\":1,\"contributes\":[{\"point\":\"home.widget\",\"id\":\"x\",\"fps\":60}]}",
         GIII_ERR_INVALID_ARG, "fps is 1..4"},
        {"{\"schema\":1,\"contributes\":[{\"point\":\"file.viewer\",\"id\":\"x\"}]}",
         GIII_ERR_INVALID_ARG, "needs 1..4 types"},
        {"{\"schema\":1,\"contributes\":[{\"point\":\"file.viewer\",\"id\":\"x\",\"types\":"
         "[\"bmp\"]}]}",
         GIII_ERR_INVALID_ARG, "not a type"},
        {"{\"schema\":1,\"contributes\":[{\"point\":\"home.widget\",\"id\":\"x\"},{\"point\":"
         "\"home.widget\",\"id\":\"x\"}]}",
         GIII_ERR_INVALID_ARG, "used twice"},
        {"{\"schema\":1,\"contributes\":[{\"point\":\"home.widget\",\"id\":\"x\",\"script\":"
         "\"x\"}]}",
         GIII_ERR_INVALID_ARG, "unknown key script"},
        {"{\"schema\":1,\"contributes\":[{\"point\":\"background.job\",\"id\":\"x\",\"every_s\":1}]"
         "}",
         GIII_ERR_INVALID_ARG, "300..86400"},
        {"{\"schema\":1,\"contributes\":[{\"point\":\"home.widget\",\"id\":\"x\",\"entry\":"
         "\"../../os.lua\"}]}",
         GIII_ERR_INVALID_ARG, "entry is a file of the package"},
        {"[1]", GIII_ERR_CORRUPT, "not a JSON object"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        why[0] = '\0';
        CHECK(giii_ext_add_package(&reg, "dev.bad.x", bad[i].json, strlen(bad[i].json), why,
                                   sizeof(why)) == bad[i].err);
        CHECK_CONTAINS(why, bad[i].msg);
    }
    /* what an instance of a point may use */
    uint32_t all = 0xFFFFFFFFu;
    CHECK(!(giii_ext_allowed_perms(GIII_EP_HOME_WIDGET, all) & GIII_PERM_CAMERA));
    CHECK(!(giii_ext_allowed_perms(GIII_EP_INPUT_METHOD, all) & GIII_PERM_NETWORK));
    CHECK(giii_ext_allowed_perms(GIII_EP_LAUNCHER, GIII_PERM_NETWORK) == GIII_PERM_NETWORK);
}

static void test_widgets_live_on_home(void)
{
    fresh();
    install_sample("pet", "dev.giiicon.ext.pet", "widget.lua");
    install_sample("music", "dev.giiicon.ext.music", "widget.lua");
    giii_widgets_set(&widgets, NULL, 0);
    CHECK(widgets.n == 2);
    step(500000);
    CHECK(starts == 0); /* not on screen: nothing runs */
    giii_widgets_visible(&widgets, true, now);
    step(300000);
    CHECK(starts == 2 && widgets.slot[0].owner != 0 && widgets.slot[1].owner != 0);
    CHECK(widgets.slot[0].w == 96 && widgets.slot[1].w == 192); /* 1x1 and 2x1 */
    CHECK(any_pixel(widgets.slot[0].px, 96 * 64) && any_pixel(widgets.slot[1].px, 192 * 64));
    /* the pet ticks at 2 per second, the music widget at 1 */
    int p0 = presents_of(widgets.slot[0].owner), m0 = presents_of(widgets.slot[1].owner);
    step(3000000);
    int dp = presents_of(widgets.slot[0].owner) - p0, dm = presents_of(widgets.slot[1].owner) - m0;
    CHECK(dp >= 5 && dp <= 7 && dm >= 2 && dm <= 4);
    /* off screen: no ticks, the pet saved its food */
    giii_widgets_visible(&widgets, false, now);
    step(200000);
    p0 = presents_of(widgets.slot[0].owner);
    step(3000000);
    CHECK(presents_of(widgets.slot[0].owner) == p0);
    bool saved = false;
    for (int i = 0; i < 16; i++) {
        saved =
            saved || (saves[i].owner == widgets.slot[0].owner && strcmp(saves[i].slot, "pet") == 0);
    }
    CHECK(saved);
    /* a tap feeds the pet */
    giii_widgets_visible(&widgets, true, now);
    step(200000);
    CHECK(giii_widgets_tap(&widgets, 0, 48, 30) == GIII_OK);
    CHECK(giii_widgets_tap(&widgets, 0, 500, 30) == GIII_ERR_INVALID_ARG);
    step(200000);
}

static const char *crash_src = "giii.on('tick', function() error('boom') end)";
static const char *oom_src = "local t = {} giii.on('tick', function() for i = 1, 1e7 do "
                             "t[#t + 1] = ('x'):rep(1000) end end)";
static const char *spin_src = "giii.on('tick', function() while true do end end)";

static const char *slot_pkg(uint8_t i)
{
    const giii_ext_t *e = giii_ext_get(widgets.reg, widgets.slot[i].h);
    return e != NULL ? e->pkg : "";
}

static void test_widget_order_follows_home_widgets(void)
{
    fresh();
    install_sample("pet", "dev.giiicon.ext.pet", "widget.lua");
    install_sample("music", "dev.giiicon.ext.music", "widget.lua");
    giii_widgets_order(&widgets, NULL);
    CHECK(widgets.n == 2);
    const char *first = slot_pkg(0), *second = slot_pkg(1);
    char swapped[160];
    (void)snprintf(swapped, sizeof(swapped), "%s,%s", second, first);
    /* the owner's order; a running widget keeps its surface across the move */
    giii_widgets_visible(&widgets, true, now);
    step(300000);
    giii_owner_t owner = widgets.slot[1].owner;
    giii_widgets_order(&widgets, swapped);
    CHECK(widgets.n == 2 && strcmp(slot_pkg(0), second) == 0 && strcmp(slot_pkg(1), first) == 0);
    CHECK(widgets.slot[0].owner == owner);
    CHECK(giii_widgets_pos(&widgets, widgets.slot[1].h) == 1);
    /* only one listed: it goes first, the other still shows */
    giii_widgets_order(&widgets, second);
    CHECK(widgets.n == 2 && strcmp(slot_pkg(0), second) == 0);
    /* packages that are not there and junk are skipped */
    giii_widgets_order(&widgets, "dev.example.gone,,x");
    CHECK(widgets.n == 2 && strcmp(slot_pkg(0), first) == 0);
    giii_widgets_order(&widgets, "");
    CHECK(widgets.n == 2 && strcmp(slot_pkg(0), first) == 0);
    giii_ext_handle_t none = {0xFFFF, 0xFFFF};
    CHECK(giii_widgets_pos(&widgets, none) == -1);
    /* "move up" for the second gives the order with it first; the first stays first */
    char up[160];
    CHECK(giii_widgets_up(&widgets, widgets.slot[1].h, up, sizeof(up)) == GIII_OK);
    CHECK(strcmp(up, swapped) == 0);
    giii_widgets_order(&widgets, up);
    CHECK(strcmp(slot_pkg(0), second) == 0);
    CHECK(giii_widgets_up(&widgets, widgets.slot[0].h, up, sizeof(up)) == GIII_OK);
    CHECK(strncmp(up, second, strlen(second)) == 0);
    CHECK(giii_widgets_up(&widgets, none, up, sizeof(up)) == GIII_ERR_NOT_FOUND);
    CHECK(giii_widgets_up(&widgets, widgets.slot[1].h, up, 8) == GIII_ERR_NO_SPACE);
    giii_widgets_stop_all(&widgets);
}

static void test_bad_widgets_do_not_take_the_os_down(void)
{
    fresh();
    install_sample("pet", "dev.giiicon.ext.pet", "widget.lua");
    const char *srcs[] = {crash_src, oom_src, spin_src};
    const char *ids[] = {"dev.bad.crash", "dev.bad.oom", "dev.bad.spin"};
    for (int i = 0; i < 3; i++) {
        add_pkg(ids[i], "w.lua", srcs[i]);
        const char *j = "{\"schema\":1,\"contributes\":[{\"point\":\"home.widget\",\"id\":\"w\","
                        "\"fps\":4,\"entry\":\"w.lua\"}]}";
        char why[200];
        CHECK(giii_ext_add_package(&reg, ids[i], j, strlen(j), why, sizeof(why)) == GIII_OK);
    }
    giii_widgets_set(&widgets, NULL, 0);
    CHECK(widgets.n == 4);
    giii_widgets_visible(&widgets, true, now);
    step(30000000); /* 30 s: each bad one fails, is retried, and gives up the third time */
    giii_ext_handle_t h;
    int disabled = 0;
    for (uint32_t i = 0; giii_ext_nth(&reg, GIII_EP_HOME_WIDGET, i, false, &h); i++) {
        const giii_ext_t *e = giii_ext_get(&reg, h);
        if (e->disabled) {
            disabled++;
            CHECK(e->why[0] != '\0' && strncmp(e->pkg, "dev.bad.", 8) == 0);
        }
    }
    CHECK(disabled == 3);
    /* the good one is still alive and ticking; the OS still launches things */
    CHECK(widgets.n == 1 && widgets.slot[0].owner != 0);
    int p0 = presents_of(widgets.slot[0].owner);
    step(1000000);
    CHECK(presents_of(widgets.slot[0].owner) > p0);
    pkg_t *viewer = add_pkg("dev.giiicon.ext.viewer2", "main.lua", "giii.gfx.present()");
    CHECK(launch(viewer, GIII_EP_FILE_VIEWER, 0) != GIII_OWNER_NONE);
    giii_sup_diag_t d;
    giii_sup_diag(&sup, &d);
    CHECK(d.apps_running >= 2);
    /* the owner can turn a disabled one back on */
    for (uint32_t i = 0; giii_ext_nth(&reg, GIII_EP_HOME_WIDGET, i, false, &h); i++) {
        if (giii_ext_get(&reg, h)->disabled) {
            CHECK(giii_ext_set_enabled(&reg, h, true) == GIII_OK &&
                  !giii_ext_get(&reg, h)->disabled);
            break;
        }
    }
}

static void test_update_and_removal_leave_nothing_behind(void)
{
    fresh();
    install_sample("pet", "dev.giiicon.ext.pet", "widget.lua");
    giii_widgets_set(&widgets, NULL, 0);
    giii_widgets_visible(&widgets, true, now);
    step(300000);
    giii_ext_handle_t old = widgets.slot[0].h;
    uint32_t old_owner = widgets.slot[0].owner;
    CHECK(old_owner != 0 && giii_ext_valid(&reg, old));
    /* update: the same package, a new version */
    install_sample("pet", "dev.giiicon.ext.pet", "widget.lua");
    CHECK(!giii_ext_valid(&reg, old)); /* the old handle no longer names anything */
    step(300000);
    giii_app_instance_t *a = giii_sup_app(&sup, (giii_owner_t)old_owner);
    CHECK(a == NULL || a->state == GIII_APP_STOPPED || a->state == GIII_APP_FAILED ||
          widgets.slot[0].owner != old_owner);
    giii_widgets_set(&widgets, NULL, 0);
    step(300000);
    CHECK(widgets.n == 1 && giii_ext_valid(&reg, widgets.slot[0].h));
    /* removal: the widget stops and its entry goes */
    uint32_t owner = widgets.slot[0].owner;
    giii_ext_remove_package(&reg, "dev.giiicon.ext.pet");
    step(300000);
    CHECK(widgets.n == 0);
    a = giii_sup_app(&sup, (giii_owner_t)owner);
    CHECK(a == NULL || a->state == GIII_APP_STOPPED || a->state == GIII_APP_FAILED);
    giii_ext_handle_t h;
    CHECK(!giii_ext_nth(&reg, GIII_EP_HOME_WIDGET, 0, false, &h));
}

/* a 24-bit 8x8 BMP, all orange */
static size_t tiny_bmp(uint8_t *out)
{
    const int w = 8, hh = 8, stride = 24;
    size_t n = 54 + (size_t)stride * hh;
    memset(out, 0, n);
    out[0] = 'B';
    out[1] = 'M';
    uint32_t total = (uint32_t)n, off = 54, hs = 40;
    memcpy(out + 2, &total, 4);
    memcpy(out + 10, &off, 4);
    memcpy(out + 14, &hs, 4);
    memcpy(out + 18, &w, 4);
    memcpy(out + 22, &hh, 4);
    out[26] = 1;
    out[28] = 24;
    for (size_t i = 54; i < n; i += 3) {
        out[i] = 0;
        out[i + 1] = 136;
        out[i + 2] = 255;
    }
    return n;
}

static void test_intents_reach_the_chosen_app_only(void)
{
    fresh();
    install_sample("viewer", "dev.giiicon.ext.viewer", "main.lua");
    giii_ext_handle_t c[4];
    CHECK(giii_ext_candidates(&reg, GIII_EP_FILE_VIEWER, "image/bmp", c, 4) == 1);
    CHECK(giii_ext_candidates(&reg, GIII_EP_SHARE_TARGET, "image/png", c, 4) == 1); /* image/ + * */
    CHECK(giii_ext_candidates(&reg, GIII_EP_SHARE_TARGET, "audio/wav", c, 4) == 0);
    /* a second viewer: the owner's default comes first */
    add_pkg("dev.other.viewer", "main.lua", "giii.gfx.present()");
    const char *j = "{\"schema\":1,\"contributes\":[{\"point\":\"file.viewer\",\"id\":\"v\","
                    "\"types\":[\"image/bmp\"],\"priority\":10}]}";
    char why[200];
    CHECK(giii_ext_add_package(&reg, "dev.other.viewer", j, strlen(j), why, sizeof(why)) ==
          GIII_OK);
    CHECK(giii_ext_candidates(&reg, GIII_EP_FILE_VIEWER, "image/bmp", c, 4) == 2);
    CHECK(strcmp(giii_ext_get(&reg, c[0])->pkg, "dev.other.viewer") == 0); /* priority */
    CHECK(giii_ext_set_default(&reg, "image/bmp", c[1]) == GIII_OK);
    CHECK(giii_ext_candidates(&reg, GIII_EP_FILE_VIEWER, "image/bmp", c, 4) == 2);
    CHECK(strcmp(giii_ext_get(&reg, c[0])->pkg, "dev.giiicon.ext.viewer") == 0); /* owner wins */

    /* an app shares text: the OS (the chooser) sends it to the share target */
    pkg_t *sender = add_pkg("dev.example.notes", "main.lua",
                            "giii.on('tick', function() giii.share('giii.share', 'text/plain', "
                            "'hello from notes') end)");
    giii_owner_t from = launch(sender, GIII_EP_LAUNCHER, 65536);
    giii_event_t tick = {.type = GIII_EVT_TICK, .t_us = now};
    CHECK(giii_sup_post(&sup, from, &tick) == GIII_OK);
    run(3);
    CHECK(shared.n == 1 && shared.from == from && strcmp(shared.type, "text/plain") == 0);
    pkg_t *vp = pkg_of("dev.giiicon.ext.viewer");
    giii_owner_t viewer = launch(vp, GIII_EP_SHARE_TARGET, 0);
    CHECK(viewer != GIII_OWNER_NONE);
    CHECK(giii_sup_send_intent(&sup, from, viewer, shared.action, shared.type, shared.data,
                               (uint16_t)strlen(shared.data), 5000000) == GIII_OK);
    run(4);
    /* a file: copied into the viewer's own slot, the intent names the slot */
    static uint8_t bmp[256];
    size_t n = tiny_bmp(bmp);
    CHECK(save_write(NULL, viewer, "inbox", bmp, n) == GIII_OK);
    memset(screen_px, 0, sizeof(screen_px));
    CHECK(giii_sup_send_intent(&sup, GIII_OWNER_OS, viewer, "giii.view", "image/bmp", "inbox", 5,
                               5000000) == GIII_OK);
    run(4);
    uint16_t orange = giii_rgb(255, 136, 0);
    CHECK(screen_px[(90 + 3) * 320 + 120 + 3] == orange); /* the viewer drew the image */
    /* an app that did not ask for the action never gets it */
    CHECK(giii_sup_send_intent(&sup, from, from, "giii.view", "image/bmp", "inbox", 5, 5000000) ==
          GIII_ERR_DENIED);
    /* removing a viewer drops it from choices and defaults */
    giii_ext_remove_package(&reg, "dev.giiicon.ext.viewer");
    CHECK(giii_ext_candidates(&reg, GIII_EP_FILE_VIEWER, "image/bmp", c, 4) == 1);
    giii_ext_handle_t d;
    CHECK(!giii_ext_default(&reg, "image/bmp", &d));
}

static void test_replacement_shell(void)
{
    fresh();
    giii_memfs_t mem;
    giii_fs_t fs;
    giii_saves_t saves_store;
    giii_memfs_init(&mem, &fs, 1u << 20);
    CHECK(giii_saves_init(&saves_store, &fs, "/data/dev.giiicon.os/.saves", 3) == GIII_OK);
    giii_ext_init(&reg, &saves_store, false);
    install_sample("launcher", "dev.giiicon.ext.launcher", "main.lua");
    giii_ext_handle_t l, cur;
    CHECK(giii_ext_nth(&reg, GIII_EP_LAUNCHER, 0, true, &l));
    CHECK(!giii_ext_launcher(&reg, &cur)); /* built-in until the owner chooses */
    /* trial, not kept: back to the built-in shell */
    CHECK(giii_ext_launcher_try(&reg, l, now) == GIII_OK);
    CHECK(giii_ext_launcher(&reg, &cur) && cur.idx == l.idx);
    CHECK(!giii_ext_tick(&reg, now + 14000000));
    CHECK(giii_ext_tick(&reg, now + 16000000) && !giii_ext_launcher(&reg, &cur));
    /* trial and a power cut: back too */
    CHECK(giii_ext_launcher_try(&reg, l, now) == GIII_OK);
    giii_ext_init(&reg, &saves_store, false); /* restart: the owner's choices load first */
    bool reverted = false;
    CHECK(giii_ext_load(&reg, &reverted) == GIII_OK && reverted);
    install_sample("launcher", "dev.giiicon.ext.launcher", "main.lua");
    CHECK(!giii_ext_launcher(&reg, &cur));
    /* kept: it runs as Home and asks the OS to open things */
    CHECK(giii_ext_nth(&reg, GIII_EP_LAUNCHER, 0, true, &l));
    CHECK(giii_ext_launcher_try(&reg, l, now) == GIII_OK &&
          giii_ext_launcher_keep(&reg) == GIII_OK);
    giii_ext_init(&reg, &saves_store, false);
    CHECK(giii_ext_load(&reg, &reverted) == GIII_OK && !reverted);
    install_sample("launcher", "dev.giiicon.ext.launcher", "main.lua");
    CHECK(giii_ext_launcher(&reg, &cur)); /* kept across a restart (and an update) */
    giii_owner_t home = launch(pkg_of("dev.giiicon.ext.launcher"), GIII_EP_LAUNCHER, 0);
    CHECK(home != GIII_OWNER_NONE && any_pixel(screen_px, 320 * 240));
    giii_event_t tap[2] = {
        {.type = GIII_EVT_INPUT, .a = (int32_t)(1u | 1u << 8), .b = (int32_t)(40u | 200u << 16)},
        {.type = GIII_EVT_INPUT, .a = (int32_t)(1u | 3u << 8), .b = (int32_t)(40u | 200u << 16)}};
    CHECK(giii_sup_post(&sup, home, &tap[0]) == GIII_OK &&
          giii_sup_post(&sup, home, &tap[1]) == GIII_OK);
    run(4);
    CHECK(shared.n == 1 && strcmp(shared.action, "giii.shell") == 0 &&
          strcmp(shared.type, "screen/settings") == 0);
    /* it crashes: the OS turns it off and the built-in shell is Home again */
    giii_ext_launcher_off(&reg, "stopped: GIII_ERR_CORRUPT");
    CHECK(!giii_ext_launcher(&reg, &cur));
    /* safe mode: never a replacement shell, whatever was chosen */
    CHECK(giii_ext_launcher_try(&reg, l, now) == GIII_OK &&
          giii_ext_launcher_keep(&reg) == GIII_OK);
    giii_ext_init(&reg, &saves_store, true);
    CHECK(giii_ext_load(&reg, &reverted) == GIII_OK);
    install_sample("launcher", "dev.giiicon.ext.launcher", "main.lua");
    CHECK(!giii_ext_launcher(&reg, &cur));
    CHECK(!giii_ext_nth(&reg, GIII_EP_HOME_WIDGET, 0, true, &cur));
    giii_memfs_free(&mem);
}

/* --- through the shell: Home widgets, Settings > Extensions, the chooser, the Home trial -------
 */

static giii_shell_t *sh;
static giii_ext_share_t pending_share;
static int chosen_i = -9;
static bool chosen_always;
static int launcher_ends, launcher_keeps;

static bool sh_widget(void *ctx, uint8_t i, giii_shell_image_t *out)
{
    (void)ctx;
    if (i >= widgets.n || widgets.slot[i].px == NULL) {
        return false;
    }
    *out = (giii_shell_image_t){widgets.slot[i].px, widgets.slot[i].w, widgets.slot[i].hgt};
    return true;
}

static int taps;
static void sh_widget_tap(void *ctx, uint8_t i, int16_t x, int16_t y)
{
    (void)ctx;
    if (giii_widgets_tap(&widgets, i, x, y) == GIII_OK) {
        taps++;
    }
}

static void sh_home_visible(void *ctx, bool on)
{
    (void)ctx;
    giii_widgets_visible(&widgets, on, now);
}

static bool sh_ext_item(void *ctx, uint32_t i, giii_sh_ext_t *out)
{
    (void)ctx;
    giii_ext_handle_t h;
    if (!giii_ext_sh_item(&reg, i, GIII_LANG_EN, out, &h))
        return false;
    out->home_pos = (int8_t)giii_widgets_pos(&widgets, h);
    return true;
}

static char home_widgets[160]; /* the owner's home.widgets */

static int sh_widget_up(void *ctx, uint32_t i)
{
    (void)ctx;
    giii_ext_handle_t h;
    giii_sh_ext_t e;
    if (!giii_ext_sh_item(&reg, i, GIII_LANG_EN, &e, &h))
        return GIII_ERR_NOT_FOUND;
    giii_err_t err = giii_widgets_up(&widgets, h, home_widgets, sizeof(home_widgets));
    if (err == GIII_OK)
        giii_widgets_order(&widgets, home_widgets);
    return err;
}

static int sh_ext_toggle(void *ctx, uint32_t i)
{
    (void)ctx;
    return giii_ext_sh_toggle(&reg, i);
}

static int sh_launcher_try(void *ctx, uint32_t i)
{
    (void)ctx;
    giii_ext_handle_t h;
    giii_sh_ext_t e;
    return giii_ext_sh_item(&reg, i, GIII_LANG_EN, &e, &h) ? giii_ext_launcher_try(&reg, h, now)
                                                           : GIII_ERR_NOT_FOUND;
}

static int sh_launcher_end(void *ctx, bool keep)
{
    (void)ctx;
    launcher_ends++;
    if (keep) {
        launcher_keeps++;
        return giii_ext_launcher_keep(&reg);
    }
    giii_ext_launcher_off(&reg, "");
    return GIII_OK;
}

static bool sh_launcher_trial(void *ctx)
{
    (void)ctx;
    return reg.prefs.launcher_pending[0] != '\0';
}

static void sh_chosen(void *ctx, int i, bool always)
{
    (void)ctx;
    chosen_i = i;
    chosen_always = always;
    giii_ext_handle_t to;
    (void)giii_ext_share_answer(&reg, &pending_share, i, always, &to);
}

static bool sh_load(void *ctx, const char *key, void *buf, size_t len)
{
    (void)ctx;
    giii_shell_prefs_t p = {
        .lang = GIII_LANG_EN, .scale = 1, .volume = 60, .brightness = 70, .first_run_done = true};
    if (strcmp(key, "shell.prefs") != 0 || len != sizeof(p)) {
        return false;
    }
    memcpy(buf, &p, len);
    return true;
}

static const giii_shell_ops_t sh_ops = {.load = sh_load,
                                        .widget = sh_widget,
                                        .widget_tap = sh_widget_tap,
                                        .home_visible = sh_home_visible,
                                        .ext_item = sh_ext_item,
                                        .ext_toggle = sh_ext_toggle,
                                        .widget_up = sh_widget_up,
                                        .launcher_try = sh_launcher_try,
                                        .launcher_end = sh_launcher_end,
                                        .launcher_trial = sh_launcher_trial,
                                        .chosen = sh_chosen};

static void sh_step(int64_t us)
{
    for (int64_t t = 0; t < us; t += 100000) {
        now += 100000;
        giii_widgets_tick(&widgets, now);
        run(2);
        giii_shell_tick(sh, now);
        (void)giii_shell_render(sh);
    }
}

static bool sh_tap(const char *text)
{
    int16_t x, y;
    (void)giii_shell_render(sh);
    if (!giii_shell_find(sh, text, 0, &x, &y)) {
        fprintf(stderr, "  no \"%s\" on %s\n", text, giii_shell_screen_name(giii_shell_screen(sh)));
        return false;
    }
    giii_input_event_t e = {.kind = GIII_IN_TOUCH, .phase = GIII_PH_DOWN, .x = x, .y = y};
    giii_shell_input(sh, &e);
    e.phase = GIII_PH_UP;
    giii_shell_input(sh, &e);
    sh_step(200000);
    return true;
}

static bool sh_has(const char *text)
{
    const giii_shell_row_t *rows;
    size_t n = giii_shell_rows(sh, &rows);
    for (size_t i = 0; i < n; i++) {
        if (strstr(rows[i].title, text) != NULL || strstr(rows[i].sub, text) != NULL) {
            return true;
        }
    }
    return false;
}

static void test_through_the_shell(void)
{
    fresh();
    install_sample("pet", "dev.giiicon.ext.pet", "widget.lua");
    install_sample("viewer", "dev.giiicon.ext.viewer", "main.lua");
    install_sample("launcher", "dev.giiicon.ext.launcher", "main.lua");
    install_sample("music", "dev.giiicon.ext.music", "widget.lua");
    giii_widgets_set(&widgets, NULL, 0);
    giii_canvas_init(&screen, screen_px, 320, 240, 320);
    static uint16_t shell_px[320 * 240];
    giii_canvas_t shell_screen;
    giii_canvas_init(&shell_screen, shell_px, 320, 240, 320);
    sh = giii_shell_create(&sh_ops, &shell_screen);
    CHECK(sh != NULL);
    /* Home on screen: the pet starts and its frame is a row of Home */
    sh_step(600000);
    giii_shell_home(sh); /* rebuild with the widget's surface */
    sh_step(300000);
    CHECK(widgets.visible && widgets.slot[0].owner != 0);
    CHECK(sh_has("Widget 1"));
    CHECK(sh_tap("Widget 1") && taps == 1); /* the tap reaches the widget, in its coordinates */
    /* leaving Home suspends it */
    CHECK(sh_tap("Settings") && !widgets.visible);
    CHECK(sh_tap("Extensions"));
    CHECK(strcmp(giii_shell_screen_name(giii_shell_screen(sh)), "extensions") == 0);
    CHECK(sh_has("Home widgets") && sh_has("Share targets") && sh_has("Home screens"));
    /* turning the pet off stops it */
    const giii_shell_row_t *rows;
    size_t n = giii_shell_rows(sh, &rows);
    const char *pet = NULL;
    for (size_t i = 0; i < n; i++) {
        if (rows[i].action != 0 && rows[i].on && strstr(rows[i].title, "Pet") != NULL) {
            pet = "Pet";
        }
    }
    CHECK(pet != NULL);
    CHECK(sh_tap("Pet"));
    giii_ext_handle_t ph;
    CHECK(giii_ext_nth(&reg, GIII_EP_HOME_WIDGET, 0, false, &ph) &&
          giii_ext_get(&reg, ph)->disabled);
    CHECK(sh_tap("Pet") && !giii_ext_get(&reg, ph)->disabled); /* and back on */
    /* the order on Home: tap the second one to move it up */
    giii_widgets_order(&widgets, NULL); /* the glue follows the registry after a toggle */
    CHECK(giii_shell_open(sh, GIII_SCR_SETTINGS) && sh_tap("Extensions"));
    CHECK(sh_has("Order on Home") && sh_has("1. Pet") && sh_has("2. Music"));
    CHECK(sh_tap("2. Music"));
    CHECK(sh_has("1. Music") && sh_has("2. Pet"));
    CHECK(strcmp(giii_ext_get(&reg, widgets.slot[0].h)->pkg, "dev.giiicon.ext.music") == 0);
    CHECK(strcmp(home_widgets, "dev.giiicon.ext.music,dev.giiicon.ext.pet") == 0);
    /* the chooser: an app shares an image */
    char names[GIII_SH_CHOICES][48];
    uint8_t nn = 0;
    bool ask = false;
    giii_ext_handle_t to;
    CHECK(giii_ext_share_begin(&reg, &pending_share, 7, "giii.share", "image/bmp", "inbox", 5,
                               GIII_LANG_EN, names, &nn, &ask, &to) == GIII_OK &&
          ask && nn == 1);
    uint8_t n2;
    char names2[GIII_SH_CHOICES][48];
    CHECK(giii_ext_share_begin(&reg, &pending_share, 7, "giii.share", "image/bmp", "x", 1,
                               GIII_LANG_EN, names2, &n2, &ask, &to) == GIII_ERR_BUSY);
    ask = true;
    giii_shell_choose(sh, "photo.bmp", (const char(*)[48])names, nn);
    CHECK(strcmp(giii_shell_screen_name(giii_shell_screen(sh)), "chooser") == 0);
    /* HOME is "no": nothing is sent */
    giii_shell_home(sh);
    CHECK(chosen_i == -1 && !pending_share.pending);
    CHECK(giii_ext_share_begin(&reg, &pending_share, 7, "giii.share", "image/bmp", "inbox", 5,
                               GIII_LANG_EN, names, &nn, &ask, &to) == GIII_OK &&
          ask);
    giii_shell_choose(sh, "photo.bmp", (const char(*)[48])names, nn);
    CHECK(sh_tap("Always use this") && sh_tap(names[0]));
    CHECK(chosen_i == 0 && chosen_always);
    /* chosen once with "always": the next share goes straight there */
    CHECK(giii_ext_share_begin(&reg, &pending_share, 7, "giii.share", "image/bmp", "inbox", 5,
                               GIII_LANG_EN, names, &nn, &ask, &to) == GIII_OK &&
          !ask && giii_ext_valid(&reg, to));
    /* nobody takes it */
    CHECK(giii_ext_share_begin(&reg, &pending_share, 7, "giii.share", "audio/wav", "x", 1,
                               GIII_LANG_EN, names, &nn, &ask, &to) == GIII_ERR_NOT_FOUND);
    /* the replacement Home: tried, not kept in time, back */
    giii_shell_home(sh);
    CHECK(sh_tap("Settings") && sh_tap("Extensions") && sh_tap("Big buttons"));
    giii_ext_handle_t cur;
    CHECK(giii_ext_launcher(&reg, &cur));
    giii_shell_home(sh);
    CHECK(strcmp(giii_shell_screen_name(giii_shell_screen(sh)), "launcher-try") == 0);
    sh_step(16000000);
    CHECK(!giii_ext_launcher(&reg, &cur) && launcher_keeps == 0);
    CHECK(strcmp(giii_shell_screen_name(giii_shell_screen(sh)), "home") == 0);
    /* tried and kept */
    CHECK(sh_tap("Settings") && sh_tap("Extensions") && sh_tap("Big buttons"));
    giii_shell_home(sh);
    CHECK(sh_tap("Keep this Home screen") && launcher_keeps == 1);
    CHECK(giii_ext_launcher(&reg, &cur));
    giii_shell_home(sh);
    CHECK(strcmp(giii_shell_screen_name(giii_shell_screen(sh)), "home") == 0);
    /* and the way back to the built-in Home */
    CHECK(sh_tap("Settings") && sh_tap("Extensions") && sh_tap("Back to the built-in Home"));
    CHECK(!giii_ext_launcher(&reg, &cur));
    giii_shell_destroy(sh);
    sh = NULL;
}

/* The SDK's templates (sdk/templates/extensions) are what the device accepts. */
static void test_templates_are_accepted(void)
{
    static const char *const dirs[] = {"widget", "launcher", "share-target"};
    giii_ext_init(&reg, NULL, false);
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        char path[512];
        size_t n;
        (void)snprintf(path, sizeof(path), "%s/../sdk/templates/extensions/%s/contributes.json",
                       GIII_EXAMPLES, dirs[i]);
        char *json = slurp(path, &n);
        char why[200] = "";
        CHECK(json != NULL &&
              giii_ext_add_package(&reg, dirs[i], json, n, why, sizeof(why)) == GIII_OK);
        CHECK(why[0] == '\0');
        free(json);
    }
}

int main(void)
{
    RUN(test_contributions_parse);
    RUN(test_widgets_live_on_home);
    RUN(test_widget_order_follows_home_widgets);
    RUN(test_bad_widgets_do_not_take_the_os_down);
    RUN(test_update_and_removal_leave_nothing_behind);
    RUN(test_intents_reach_the_chosen_app_only);
    RUN(test_replacement_shell);
    RUN(test_through_the_shell);
    RUN(test_templates_are_accepted);
    giii_widgets_stop_all(&widgets);
    device();
    for (int i = 0; i < npkgs; i++) {
        free(pkgs[i].img);
    }
    for (int i = 0; i < 16; i++) {
        free(saves[i].data);
    }
    TEST_EXIT();
}
