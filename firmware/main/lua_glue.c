#include "lua_glue.h"

#include "bus_glue.h"
#include "ext_glue.h"
#include "giii/usb/otg.h"
#include "otg_glue.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_expression_with_stack.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "giii/storage/save.h"
#include "wasm_glue.h"

static const char *TAG = "giii.lua";

#define TICK_US (33 * 1000) /* ~30 frames per second for the foreground Lua app */
#define MAX_SUBS 8
#define MIC_RING 4096 /* samples, power of two */

static lua_glue_config_t s_cfg;
static giii_lua_runtime_t *s_rt;
static giii_lua_host_t s_host;

/*
 * Lua recurses in C (pcall, metamethods, coroutines, require, the parser) about 500 B per
 * level, up to LUAI_MAXCCALLS (40). The OS task has 16 KB, shared with the shell and services, so
 * every entry into Lua runs on this stack instead (ESP-IDF's shared-stack call; the end-of-stack
 * watchpoint moves with it). Reserved at start, while internal RAM still has a contiguous 32 KB
 * block: later (Wi-Fi, display, audio buffers) it may not, and every Lua launch would fail with
 * NO_MEM. Nested entries stay on it.
 */
#define LUA_STACK_BYTES (32 * 1024) /* internal RAM: flash writes (saves) happen on it */
static uint8_t *s_stack;
static SemaphoreHandle_t s_stack_lock;
static bool s_on_stack;
static size_t s_min_free = LUA_STACK_BYTES; /* lowest seen since the last reset */
static giii_runtime_t s_inner;              /* giii_lua's own adapter ops */

enum { OP_VALIDATE, OP_CREATE, OP_DELIVER, OP_DESTROY, OP_RELOAD };

static struct {
    int op;
    giii_err_t err;
    const giii_app_desc_t *desc;
    giii_app_instance_t *inst;
    void *state;
    void **out_state;
    const giii_event_t *ev;
    giii_owner_t owner;
    const uint8_t *img;
    size_t len;
    char *why;
    size_t why_len;
} s_call;

/* The latest sample of each subscription, written by the sensor service's callback. */
static struct {
    bool used;
    giii_owner_t owner;
    uint16_t sub;
    bool have;
    giii_sensor_sample_t s;
} s_subs[MAX_SUBS];

typedef struct {
    giii_aring_t ring;
    int16_t buf[MIC_RING];
    giii_owner_t owner;
    int session;
} mic_t;

/* --- saves: the app's own directory, chosen from the owner ------------------------------ */

static giii_err_t saves_of(giii_owner_t o, const char *slot, giii_saves_t *out)
{
    if (s_cfg.storage == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    giii_err_t err = giii_save_check_slot(slot);
    return err != GIII_OK ? err : giii_storage_saves(s_cfg.storage, o, out);
}

static giii_err_t save_read(void *ctx, giii_owner_t o, const char *slot, void *buf, size_t cap,
                            size_t *len)
{
    (void)ctx;
    giii_saves_t sv;
    giii_err_t err = saves_of(o, slot, &sv);
    giii_save_info_t info;
    if (err == GIII_OK) {
        err = giii_save_read(&sv, slot, buf, (uint32_t)cap, &info);
    }
    *len = err == GIII_OK ? info.length : 0;
    return err;
}

static giii_err_t save_write(void *ctx, giii_owner_t o, const char *slot, const void *buf,
                             size_t len)
{
    (void)ctx;
    giii_saves_t sv;
    giii_err_t err = saves_of(o, slot, &sv);
    return err != GIII_OK ? err : giii_save_write(&sv, slot, 1, buf, (uint32_t)len);
}

static giii_err_t save_remove(void *ctx, giii_owner_t o, const char *slot)
{
    (void)ctx;
    giii_saves_t sv;
    giii_err_t err = saves_of(o, slot, &sv);
    return err != GIII_OK ? err : giii_save_delete(&sv, slot);
}

/* --- sensors -------------------------------------------------------------------------- */

static giii_err_t sensor_open(void *ctx, giii_owner_t o, uint8_t sensor, uint16_t hz, uint16_t *sub)
{
    (void)ctx;
    int slot = -1;
    for (int i = 0; i < MAX_SUBS && slot < 0; i++) {
        if (!s_subs[i].used) {
            slot = i;
        }
    }
    if (s_cfg.sensors == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (slot < 0) {
        return GIII_ERR_NO_SPACE;
    }
    char why[96];
    /* a subscription flag (GIII_SUB_*), not the sample flag GIII_SF_SCREEN */
    giii_err_t err = giii_sensors_subscribe(s_cfg.sensors, o, sensor, hz, GIII_SUB_SCREEN_FRAME,
                                            sub, why, sizeof(why));
    if (err != GIII_OK) {
        ESP_LOGW(TAG, "sensor %u at %u Hz: %s (%s)", sensor, hz, giii_err_name(err), why);
    }
    if (err == GIII_OK) {
        s_subs[slot].used = true;
        s_subs[slot].owner = o;
        s_subs[slot].sub = *sub;
        s_subs[slot].have = false;
    }
    return err;
}

static giii_err_t sensor_read(void *ctx, giii_owner_t o, uint16_t sub, giii_sensor_sample_t *out)
{
    (void)ctx;
    for (int i = 0; i < MAX_SUBS; i++) {
        if (s_subs[i].used && s_subs[i].owner == o && s_subs[i].sub == sub) {
            if (!s_subs[i].have) {
                return GIII_ERR_AGAIN; /* no sample yet */
            }
            *out = s_subs[i].s;
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

static void sensor_close(void *ctx, giii_owner_t o, uint16_t sub)
{
    (void)ctx;
    for (int i = 0; i < MAX_SUBS; i++) {
        if (s_subs[i].used && s_subs[i].owner == o && s_subs[i].sub == sub) {
            s_subs[i].used = false;
        }
    }
    (void)giii_sensors_unsubscribe(s_cfg.sensors, o, sub);
}

void lua_glue_sensor_sample(giii_owner_t owner, uint16_t sub, const giii_sensor_sample_t *s)
{
    for (int i = 0; i < MAX_SUBS; i++) {
        if (s_subs[i].used && s_subs[i].owner == owner && s_subs[i].sub == sub) {
            s_subs[i].s = *s;
            s_subs[i].have = true;
        }
    }
}

/* --- microphone ------------------------------------------------------------------------- */

static giii_err_t mic_open(void *ctx, giii_owner_t o, uint32_t rate, uint8_t mode, void **stream)
{
    (void)ctx;
    if (s_cfg.audio == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    mic_t *m = heap_caps_malloc(sizeof(*m), MALLOC_CAP_INTERNAL); /* written by the I2S task */
    if (m == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_aring_init(&m->ring, m->buf, MIC_RING);
    m->owner = o;
    char why[96];
    giii_err_t err = giii_audio_capture_open(s_cfg.audio, o, mode, rate, &m->ring, 0, &m->session,
                                             why, sizeof(why));
    if (err != GIII_OK) {
        ESP_LOGW(TAG, "microphone: %s (%s)", giii_err_name(err), why);
        heap_caps_free(m);
        return err;
    }
    *stream = m;
    return GIII_OK;
}

static giii_err_t mic_read(void *ctx, void *stream, int16_t *pcm, uint32_t max, uint32_t *got)
{
    (void)ctx;
    *got = giii_aring_read(&((mic_t *)stream)->ring, pcm, max);
    return GIII_OK;
}

static void mic_close(void *ctx, void *stream)
{
    (void)ctx;
    mic_t *m = stream;
    (void)giii_audio_capture_close(s_cfg.audio, m->owner, m->session);
    heap_caps_free(m);
}

/* --- bundling an installed package ------------------------------------------------------- */

giii_err_t lua_glue_bundle(giii_pkgmgr_t *pm, const giii_launch_info_t *li, uint8_t **img,
                           size_t *len, char *why, size_t why_len)
{
    /* on the heap: static DIRAM is scarce, and the OS task's stack is small */
    struct {
        char dirs[1 + GIII_MANIFEST_MAX_DEPS][160];
        char prefixes[1 + GIII_MANIFEST_MAX_DEPS][80];
        const char *dp[1 + GIII_MANIFEST_MAX_DEPS], *pp[1 + GIII_MANIFEST_MAX_DEPS];
    } *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        return GIII_ERR_NO_MEM;
    }
    int n = 0;
    (void)snprintf(t->dirs[n], sizeof(t->dirs[0]), "/packages/%.64s/%.64s", li->manifest.id,
                   li->rec.dir);
    n++;
    giii_err_t err = GIII_OK;
    for (uint8_t i = 0; i < li->manifest.dep_count; i++) {
        const char *dep = li->manifest.deps[i].id;
        const giii_pkgrec_t *r = giii_pkgmgr_find(pm, dep);
        if (r == NULL) {
            (void)snprintf(why, why_len, "dependency %s is not installed", dep);
            err = GIII_ERR_NOT_FOUND;
            break;
        }
        (void)snprintf(t->dirs[n], sizeof(t->dirs[0]), "/packages/%.64s/%.64s", r->id, r->dir);
        (void)snprintf(t->prefixes[n], sizeof(t->prefixes[0]), "dep:%.64s/", dep);
        n++;
    }
    for (int i = 0; i < n; i++) {
        t->dp[i] = t->dirs[i];
        t->pp[i] = t->prefixes[i];
    }
    if (err == GIII_OK) {
        err = giii_lua_bundle_dirs(pm->fs, t->dp, t->pp, n, img, len, why, why_len);
    }
    free(t);
    return err;
}

/* --- the Lua stack ------------------------------------------------------------------------ */

static void run_op(void)
{
    switch (s_call.op) {
    case OP_VALIDATE:
        s_call.err = s_inner.validate(s_inner.ctx, s_call.desc, s_call.why, s_call.why_len);
        break;
    case OP_CREATE:
        s_call.err = s_inner.create(s_inner.ctx, s_call.inst, s_call.out_state);
        break;
    case OP_DELIVER:
        s_call.err = s_inner.deliver(s_inner.ctx, s_call.inst, s_call.state, s_call.ev);
        break;
    case OP_DESTROY:
        s_inner.destroy(s_inner.ctx, s_call.inst, s_call.state);
        s_call.err = GIII_OK;
        break;
    case OP_RELOAD:
        s_call.err =
            giii_lua_reload(s_rt, s_call.owner, s_call.img, s_call.len, s_call.why, s_call.why_len);
        break;
    default:
        s_call.err = GIII_ERR_INVALID_ARG;
    }
}

static void on_stack(void)
{
    s_on_stack = true;
    run_op();
    s_on_stack = false;
}

static bool reserve_stack(void)
{
    if (s_stack != NULL) {
        return true;
    }
    if (s_stack_lock == NULL) {
        s_stack_lock = xSemaphoreCreateMutex();
    }
    s_stack = heap_caps_malloc(LUA_STACK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (s_stack == NULL || s_stack_lock == NULL) {
        heap_caps_free(s_stack);
        s_stack = NULL;
        ESP_LOGE(TAG, "no %u B internal block for the Lua stack (free %u, largest %u)",
                 (unsigned)LUA_STACK_BYTES,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        return false;
    }
    return true;
}

static giii_err_t call_on_lua_stack(void)
{
    if (s_on_stack) {
        run_op(); /* already on the Lua stack (an event delivered from inside Lua) */
        return s_call.err;
    }
    if (!reserve_stack()) {
        return GIII_ERR_NO_MEM; /* never run Lua on the small OS stack */
    }
    esp_execute_shared_stack_function(s_stack_lock, s_stack, LUA_STACK_BYTES, on_stack);
    /* the call fills the stack with 0xa5 first: what is still 0xa5 was never touched */
    size_t n = 0;
    while (n < LUA_STACK_BYTES && s_stack[n] == 0xa5) {
        n++;
    }
    if (n < s_min_free) {
        s_min_free = n;
    }
    return s_call.err;
}

static giii_err_t w_validate(void *ctx, const giii_app_desc_t *app, char *why, size_t why_len)
{
    (void)ctx;
    typeof(s_call) saved = s_call;
    s_call.op = OP_VALIDATE;
    s_call.desc = app;
    s_call.why = why;
    s_call.why_len = why_len;
    giii_err_t err = call_on_lua_stack();
    s_call = saved;
    return err;
}

static giii_err_t w_create(void *ctx, giii_app_instance_t *inst, void **state)
{
    (void)ctx;
    typeof(s_call) saved = s_call;
    s_call.op = OP_CREATE;
    s_call.inst = inst;
    s_call.out_state = state;
    giii_err_t err = call_on_lua_stack();
    s_call = saved;
    return err;
}

static giii_err_t w_deliver(void *ctx, giii_app_instance_t *inst, void *state,
                            const giii_event_t *ev)
{
    (void)ctx;
    typeof(s_call) saved = s_call;
    s_call.op = OP_DELIVER;
    s_call.inst = inst;
    s_call.state = state;
    s_call.ev = ev;
    giii_err_t err = call_on_lua_stack();
    s_call = saved;
    return err;
}

static void w_destroy(void *ctx, giii_app_instance_t *inst, void *state)
{
    (void)ctx;
    typeof(s_call) saved = s_call;
    s_call.op = OP_DESTROY;
    s_call.inst = inst;
    s_call.state = state;
    (void)call_on_lua_stack();
    s_call = saved;
}

giii_err_t lua_glue_reload(giii_owner_t app, const uint8_t *img, size_t len, char *why,
                           size_t why_len)
{
    if (s_rt == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    typeof(s_call) saved = s_call;
    s_call.op = OP_RELOAD;
    s_call.owner = app;
    s_call.img = img;
    s_call.len = len;
    s_call.why = why;
    s_call.why_len = why_len;
    giii_err_t err = call_on_lua_stack();
    s_call = saved;
    return err;
}

size_t lua_glue_stack_min_free(bool reset)
{
    size_t v = s_min_free;
    if (reset) {
        s_min_free = LUA_STACK_BYTES;
    }
    return v;
}

/* --- lifecycle -------------------------------------------------------------------------- */

static int64_t clock_us(void *ctx)
{
    (void)ctx;
    return esp_timer_get_time();
}

void lua_glue_poll(int64_t now_us)
{
    static int64_t next;
    if (s_rt == NULL || now_us < next) {
        return;
    }
    next = now_us + TICK_US;
    giii_sup_diag_t d;
    giii_sup_diag(s_cfg.sup, &d);
    giii_app_instance_t *a =
        d.foreground != GIII_OWNER_NONE ? giii_sup_app(s_cfg.sup, d.foreground) : NULL;
    if (a != NULL && a->runtime == &s_rt->runtime) {
        giii_event_t e = {.type = GIII_EVT_TICK, .key = 0x7401, .t_us = now_us}; /* coalesced */
        (void)giii_sup_post(s_cfg.sup, a->id, &e);
    }
}

giii_lua_runtime_t *lua_glue_runtime(void)
{
    return s_rt;
}

/* giii.share (#25): the extension glue finds the app that takes it */
static giii_err_t share(void *ctx, giii_owner_t o, const char *action, const char *type,
                        const char *data, size_t len)
{
    (void)ctx;
    return ext_glue_share(o, action, type, data, len);
}

/* giii.bus / giii.devices (#26) */
static void *bus(void *ctx)
{
    (void)ctx;
    return bus_glue_bus();
}

static void *devices(void *ctx)
{
    (void)ctx;
    return bus_glue_devices();
}

/* giii.usb (#21) */
static giii_err_t usb_lease(void *ctx, giii_owner_t o, uint8_t kind, bool on)
{
    (void)ctx;
    return otg_glue_lease(o, kind, on);
}

static giii_err_t usb_send(void *ctx, giii_owner_t o, uint8_t what, const uint8_t *data, size_t len)
{
    (void)ctx;
    return otg_glue_send(o, what, data, len);
}

static const char *usb_mode(void *ctx)
{
    (void)ctx;
    return giii_usb_mode_name(otg_glue_mode());
}

const giii_lua_host_t *lua_glue_host(void)
{
    return &s_host;
}

void lua_glue_start(const lua_glue_config_t *cfg)
{
    s_cfg = *cfg;
    /* WASM and Lua reach the same services; no private firmware API is exposed. */
    const giii_wasm_host_t services = {.save_read = save_read,
                                       .save_write = save_write,
                                       .save_remove = save_remove,
                                       .sensor_open = cfg->sensors != NULL ? sensor_open : NULL,
                                       .sensor_read = sensor_read,
                                       .sensor_close = sensor_close,
                                       .mic_open = cfg->audio != NULL ? mic_open : NULL,
                                       .mic_read = mic_read,
                                       .mic_close = mic_close,
                                       .usb_lease = usb_lease,
                                       .usb_send = usb_send,
                                       .usb_mode = usb_mode,
                                       .bus = bus,
                                       .devices = devices};
    wasm_glue_set_services(&services);
    s_host = (giii_lua_host_t){.app = wasm_glue_host(),
                               .save_read = save_read,
                               .save_write = save_write,
                               .save_remove = save_remove,
                               .sensor_open = cfg->sensors != NULL ? sensor_open : NULL,
                               .sensor_read = sensor_read,
                               .sensor_close = sensor_close,
                               .mic_open = cfg->audio != NULL ? mic_open : NULL,
                               .mic_read = mic_read,
                               .mic_close = mic_close,
                               .share = share,
                               .usb_lease = usb_lease,
                               .usb_send = usb_send,
                               .usb_mode = usb_mode,
                               .bus = bus,
                               .devices = devices};
    s_rt = heap_caps_malloc_prefer(sizeof(*s_rt), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s_rt == NULL || giii_lua_runtime_init(s_rt, cfg->sup, &s_host) != GIII_OK) {
        ESP_LOGE(TAG, "Lua runtime unavailable");
        s_rt = NULL;
        return;
    }
    s_rt->now_us = clock_us;
    s_inner = s_rt->runtime;
    (void)reserve_stack(); /* logs if internal RAM is already too fragmented */
    s_rt->runtime.validate = w_validate;
    s_rt->runtime.create = w_create;
    s_rt->runtime.deliver = w_deliver;
    s_rt->runtime.destroy = w_destroy; /* interrupt only sets a flag: it stays as it is */
    giii_sup_add_runtime(cfg->sup, &s_rt->runtime);
    ESP_LOGI(TAG, "Lua runtime (Lua 5.4.7, ABI v%d)", GIII_LUA_ABI);
}
