#include "giii/native/runtime.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/core/handle.h"
#include "giii/crypto.h"
#include "giii/gfx/cmd.h"

#define HANDLES 24
#define MAX_SPRITE_PIXELS (256 * 256)
#define MAX_PCM_FRAMES 4096
#define MAX_SAVE (64u * 1024u)
#define BLK_MAGIC 0x4E415469u

enum { H_SPRITE = 1, H_PCM = 2, H_CAM = 3, H_SENSOR = 4, H_MIC = 5 };

/* --- per-app state ------------------------------------------------------------------------- */

typedef struct blk {
    struct blk *prev, *next;
    size_t size;
    uint32_t magic;
    uint32_t dma; /* from the loader's DMA allocator */
} blk_t;

/* the payload after the header stays 16-byte aligned on 32- and 64-bit hosts */
#define BLK_HDR ((sizeof(blk_t) + 15u) & ~(size_t)15u)

typedef struct app {
    giii_native_runtime_t *rt;
    giii_owner_t id;
    char pkg[65];
    bool alive;
    void *module;
    const giii_native_app_t *app;
    uint32_t code_charge;
    giii_htable_t handles;
    giii_handle_slot_t slots[HANDLES];
    bool cam_open;
    blk_t heap; /* list head */
    volatile bool stop_tasks;
    void *tasks[GIII_NATIVE_MAX_TASKS];
    uint32_t task_stack[GIII_NATIVE_MAX_TASKS]; /* charged while the task exists */
    bool uses[GIII_NATIVE_MAX_PROVIDERS];
    bool exiting;
    int32_t exit_code;
    bool zombie; /* its code stays loaded until the users of its providers are gone */
    bool guarded;
    giii_native_stats_t st;
} app_t;

typedef struct {
    giii_canvas_t canvas;
    uint32_t bytes;
    uint16_t px[]; /* RGB565, canvas.px points here */
} sprite_t;

typedef struct {
    void *stream;
    uint8_t channels;
} pcm_t;

static giii_native_runtime_t *s_rt; /* the native ABI is process-wide: one runtime */
static app_t *s_current;            /* the app whose code the OS task is running */

static void finish(app_t *a);

static app_t *cur(void)
{
    const giii_native_loader_t *l = s_rt != NULL ? s_rt->loader : NULL;
    if (l != NULL && l->task_app != NULL) {
        app_t *t = l->task_app(l->ctx);
        if (t != NULL) {
            return t; /* called from one of the app's own tasks */
        }
    }
    return s_current;
}

static void lock(void)
{
    if (s_rt != NULL && s_rt->loader->lock != NULL) {
        s_rt->loader->lock(s_rt->loader->ctx);
    }
}

static void unlock(void)
{
    if (s_rt != NULL && s_rt->loader->unlock != NULL) {
        s_rt->loader->unlock(s_rt->loader->ctx);
    }
}

static int64_t now_us(void)
{
    return s_rt != NULL && s_rt->now_us != NULL ? s_rt->now_us(s_rt->now_ctx) : 0;
}

static const giii_wasm_host_t *apph(void)
{
    static const giii_wasm_host_t none = {0};
    const giii_lua_host_t *s = s_rt != NULL ? s_rt->host->services : NULL;
    return s != NULL && s->app != NULL ? s->app : &none;
}

static const giii_lua_host_t *svc(void)
{
    static const giii_lua_host_t none = {0};
    return s_rt != NULL && s_rt->host->services != NULL ? s_rt->host->services : &none;
}

static bool charge(app_t *a, size_t bytes)
{
    if (bytes > UINT32_MAX - a->st.mem_bytes) {
        return false;
    }
    if (a->alive && a->rt->sup != NULL &&
        giii_sup_mem_charge(a->rt->sup, a->id, (uint32_t)bytes) != GIII_OK) {
        return false;
    }
    a->st.mem_bytes += (uint32_t)bytes;
    if (a->st.mem_bytes > a->st.mem_peak) {
        a->st.mem_peak = a->st.mem_bytes;
    }
    return true;
}

static void uncharge(app_t *a, size_t bytes)
{
    if (a->alive && a->rt->sup != NULL) {
        giii_sup_mem_uncharge(a->rt->sup, a->id, (uint32_t)bytes);
    }
    a->st.mem_bytes = bytes > a->st.mem_bytes ? 0 : a->st.mem_bytes - (uint32_t)bytes;
}

/* --- the app's heap: charged, tracked, freed at exit ------------------------------------------ */

static void *heap_alloc(app_t *a, size_t n, bool dma)
{
    if (a == NULL || n > (64u << 20)) {
        return NULL;
    }
    lock();
    bool ok = charge(a, n + BLK_HDR);
    unlock();
    if (!ok) {
        return NULL;
    }
    blk_t *b;
    if (dma) {
        const giii_native_loader_t *l = a->rt->loader;
        b = l->dma_alloc != NULL ? l->dma_alloc(l->ctx, n + BLK_HDR) : NULL;
    } else {
        b = malloc(n + BLK_HDR);
    }
    lock();
    if (b == NULL) {
        uncharge(a, n + BLK_HDR);
        unlock();
        return NULL;
    }
    b->size = n;
    b->magic = BLK_MAGIC;
    b->dma = dma;
    b->next = a->heap.next;
    b->prev = &a->heap;
    a->heap.next->prev = b;
    a->heap.next = b;
    a->st.heap_blocks++;
    unlock();
    return (uint8_t *)b + BLK_HDR;
}

static blk_t *blk_of(void *p)
{
    blk_t *b = (blk_t *)((uintptr_t)p - BLK_HDR); /* the header in front of the payload */
    if (b->magic != BLK_MAGIC) {
        abort(); /* not from this heap: memory is already corrupt */
    }
    return b;
}

static void blk_release(app_t *a, blk_t *b)
{
    b->prev->next = b->next;
    b->next->prev = b->prev;
    b->magic = 0;
    a->st.heap_blocks--;
    uncharge(a, b->size + BLK_HDR);
    if (b->dma) {
        a->rt->loader->dma_free(a->rt->loader->ctx, b);
    } else {
        free(b);
    }
}

static void heap_free(app_t *a, void *p)
{
    if (p == NULL || a == NULL) {
        return;
    }
    lock();
    blk_release(a, blk_of(p));
    unlock();
}

static void *x_malloc(size_t n)
{
    return heap_alloc(cur(), n, false);
}

static void *x_calloc(size_t n, size_t m)
{
    if (m != 0 && n > SIZE_MAX / m) {
        return NULL;
    }
    void *p = heap_alloc(cur(), n * m, false);
    if (p != NULL) {
        memset(p, 0, n * m);
    }
    return p;
}

static void x_free(void *p)
{
    heap_free(cur(), p);
}

static void *x_realloc(void *p, size_t n)
{
    if (p == NULL) {
        return x_malloc(n);
    }
    if (n == 0) {
        x_free(p);
        return NULL;
    }
    size_t old = blk_of(p)->size;
    void *q = x_malloc(n);
    if (q != NULL) {
        memcpy(q, p, old < n ? old : n);
        x_free(p);
    }
    return q;
}

/* --- handles ---------------------------------------------------------------------------------- */

static void free_object(app_t *a, uint8_t type, void *obj)
{
    const giii_wasm_host_t *h = apph();
    const giii_lua_host_t *s = svc();
    if (type == H_SPRITE) {
        heap_free(a, obj);
    } else if (type == H_PCM) {
        if (h->pcm_close != NULL) {
            h->pcm_close(h->ctx, ((pcm_t *)obj)->stream);
        }
        heap_free(a, obj);
    } else if (type == H_CAM) {
        if (h->cam_close != NULL) {
            h->cam_close(h->ctx, a->id);
        }
        a->cam_open = false;
    } else if (type == H_SENSOR) {
        if (s->sensor_close != NULL) {
            s->sensor_close(s->ctx, a->id, (uint16_t)(uintptr_t)obj);
        }
    } else if (type == H_MIC) {
        if (s->mic_close != NULL) {
            s->mic_close(s->ctx, obj);
        }
    }
}

static int32_t new_handle(app_t *a, uint8_t type, void *obj)
{
    giii_handle_t hd = 0;
    giii_err_t err = giii_htable_alloc(&a->handles, type, a->id, obj, &hd);
    if (err != GIII_OK) {
        free_object(a, type, obj);
        return err;
    }
    return (int32_t)hd;
}

static giii_err_t get_obj(app_t *a, int32_t h, uint8_t type, void **obj)
{
    return a == NULL ? GIII_ERR_INVALID_ARG
                     : giii_htable_get(&a->handles, (giii_handle_t)h, type, a->id, obj);
}

static int32_t close_handle(int32_t h, uint8_t type)
{
    app_t *a = cur();
    void *obj = NULL;
    giii_err_t err = get_obj(a, h, type, &obj);
    if (err != GIII_OK) {
        return err;
    }
    (void)giii_htable_free(&a->handles, (giii_handle_t)h, a->id);
    free_object(a, type, obj);
    return GIII_OK;
}

/* --- the service C ABI 1.0 -------------------------------------------------------------------- */

static int32_t x_abi_version(void)
{
    return (GIII_NATIVE_ABI_MAJOR << 16) | GIII_NATIVE_ABI_MINOR;
}

static void x_log(int32_t level, const char *msg, uint32_t len)
{
    app_t *a = cur();
    const giii_wasm_host_t *h = apph();
    if (a != NULL && msg != NULL && h->log != NULL) {
        h->log(h->ctx, a->id, level, msg, len > 256 ? 256 : len);
    }
}

static int64_t x_time_us(void)
{
    return now_us();
}

static int32_t x_feature(const char *name)
{
    app_t *a = cur();
    const giii_wasm_host_t *h = apph();
    if (a == NULL || name == NULL || strnlen(name, 32) >= 32 || h->feature == NULL) {
        return GIII_FEATURE_UNSUPPORTED;
    }
    return (int32_t)h->feature(h->ctx, a->id, name);
}

static void x_exit(int32_t code)
{
    app_t *a = cur();
    if (a != NULL) {
        a->exiting = true;
        a->exit_code = code;
    }
}

static giii_canvas_t *surface(app_t *a)
{
    const giii_wasm_host_t *h = apph();
    return a != NULL && h->surface != NULL ? h->surface(h->ctx, a->id) : NULL;
}

static int32_t x_gfx_size(int32_t which)
{
    giii_canvas_t *c = surface(cur());
    return c == NULL ? GIII_ERR_UNSUPPORTED : which == 0 ? c->w : c->h;
}

static int32_t x_gfx_submit(const uint8_t *cmds, uint32_t len, const int32_t *sprites, uint32_t n)
{
    app_t *a = cur();
    giii_canvas_t *dst = surface(a);
    if (dst == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (cmds == NULL || n > GIII_WASM_MAX_SPRITES || (n > 0 && sprites == NULL)) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_canvas_t table[GIII_WASM_MAX_SPRITES];
    for (uint32_t i = 0; i < n; i++) {
        void *obj = NULL;
        giii_err_t err = get_obj(a, sprites[i], H_SPRITE, &obj);
        if (err != GIII_OK) {
            return err;
        }
        table[i] = ((sprite_t *)obj)->canvas;
    }
    const giii_wasm_host_t *h = apph();
    giii_cmd_ctx_t cx = {.sprites = table, .sprite_count = (uint8_t)n, .font = h->font};
    giii_cmd_result_t res = {0};
    giii_err_t err = giii_cmd_exec(dst, &cx, cmds, len, &res);
    if (h->present != NULL && !giii_rect_empty(res.damage)) {
        h->present(h->ctx, a->id, res.damage);
    }
    return err == GIII_OK ? (int32_t)res.executed : err;
}

/* The fast path: the app writes RGB565 straight into its surface, then presents. */
static int32_t x_gfx_surface(uint16_t **pixels, int32_t *stride)
{
    giii_canvas_t *c = surface(cur());
    if (c == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (pixels == NULL || stride == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    *pixels = c->px;
    *stride = c->stride;
    return GIII_OK;
}

static int32_t x_gfx_present(int32_t x, int32_t y, int32_t w, int32_t h)
{
    app_t *a = cur();
    giii_canvas_t *c = surface(a);
    const giii_wasm_host_t *hh = apph();
    if (c == NULL || hh->present == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (x < -32768 || x > 32767 || y < -32768 || y > 32767 || w < 0 || w > 32767 || h < 0 ||
        h > 32767) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_rect_t r;
    if (giii_rect_intersect((giii_rect_t){(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h},
                            (giii_rect_t){0, 0, c->w, c->h}, &r)) {
        hh->present(hh->ctx, a->id, r);
    }
    return GIII_OK;
}

static int32_t x_sprite_create(int32_t w, int32_t h, const uint16_t *px, uint32_t bytes)
{
    app_t *a = cur();
    if (a == NULL || w <= 0 || h <= 0 || w > INT16_MAX || h > INT16_MAX ||
        w * h > MAX_SPRITE_PIXELS || bytes != (uint32_t)w * (uint32_t)h * 2 || px == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    sprite_t *sp = heap_alloc(a, sizeof(*sp) + bytes, false);
    if (sp == NULL) {
        return GIII_ERR_NO_MEM;
    }
    uint16_t *dst = sp->px;
    memcpy(dst, px, bytes);
    sp->bytes = bytes;
    giii_canvas_init(&sp->canvas, dst, (int16_t)w, (int16_t)h, (int16_t)w);
    return new_handle(a, H_SPRITE, sp);
}

static int32_t x_sprite_destroy(int32_t s)
{
    return close_handle(s, H_SPRITE);
}

static int32_t x_pcm_open(int32_t rate, int32_t ch)
{
    app_t *a = cur();
    const giii_wasm_host_t *h = apph();
    if (a == NULL || h->pcm_open == NULL || h->pcm_write == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (rate < 8000 || rate > 48000 || (ch != 1 && ch != 2) ||
        giii_htable_count_owner(&a->handles, a->id, H_PCM) > 0) {
        return GIII_ERR_INVALID_ARG;
    }
    pcm_t *p = heap_alloc(a, sizeof(*p), false);
    if (p == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = h->pcm_open(h->ctx, a->id, (uint32_t)rate, (uint8_t)ch, &p->stream);
    if (err != GIII_OK) {
        heap_free(a, p);
        return err;
    }
    p->channels = (uint8_t)ch;
    return new_handle(a, H_PCM, p);
}

static int32_t x_pcm_write(int32_t h, const int16_t *frames, int32_t count)
{
    void *obj = NULL;
    giii_err_t err = get_obj(cur(), h, H_PCM, &obj);
    if (err != GIII_OK) {
        return err;
    }
    if (frames == NULL || count < 0 || count > MAX_PCM_FRAMES) {
        return GIII_ERR_INVALID_ARG;
    }
    const giii_wasm_host_t *hh = apph();
    uint32_t got = 0;
    if (hh->pcm_write == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    err = hh->pcm_write(hh->ctx, ((pcm_t *)obj)->stream, frames, (uint32_t)count, &got);
    return err == GIII_OK ? (int32_t)got : err;
}

static int32_t x_pcm_close(int32_t h)
{
    return close_handle(h, H_PCM);
}

static int32_t x_mic_open(int32_t rate, int32_t mode)
{
    app_t *a = cur();
    const giii_lua_host_t *s = svc();
    if (a == NULL || s->mic_open == NULL || s->mic_read == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (rate < 8000 || rate > 48000 || mode < 1 || mode > 4 ||
        giii_htable_count_owner(&a->handles, a->id, H_MIC) > 0) {
        return GIII_ERR_INVALID_ARG;
    }
    void *stream = NULL;
    giii_err_t err = s->mic_open(s->ctx, a->id, (uint32_t)rate, (uint8_t)mode, &stream);
    return err != GIII_OK ? err : new_handle(a, H_MIC, stream);
}

static int32_t x_mic_read(int32_t h, int16_t *samples, int32_t max)
{
    void *obj = NULL;
    giii_err_t err = get_obj(cur(), h, H_MIC, &obj);
    if (err != GIII_OK) {
        return err;
    }
    if (samples == NULL || max < 0 || max > 4096) {
        return GIII_ERR_INVALID_ARG;
    }
    const giii_lua_host_t *s = svc();
    uint32_t got = 0;
    if (s->mic_read == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    err = s->mic_read(s->ctx, obj, samples, (uint32_t)max, &got);
    return err == GIII_OK ? (int32_t)got : err;
}

static int32_t x_mic_close(int32_t h)
{
    return close_handle(h, H_MIC);
}

static int32_t x_cam_open(int32_t w, int32_t h, int32_t fmt, int32_t fps)
{
    app_t *a = cur();
    const giii_wasm_host_t *hh = apph();
    if (a == NULL || hh->cam_open == NULL || hh->cam_copy == NULL || hh->cam_release == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (a->cam_open) {
        return GIII_ERR_BUSY;
    }
    if (w <= 0 || h <= 0 || w > 640 || h > 480 || fmt <= 0 || fmt > 255 || fps <= 0 || fps > 60) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_cam_mode_t m = {(uint16_t)w, (uint16_t)h, (uint8_t)fmt, (uint8_t)fps};
    giii_err_t err = hh->cam_open(hh->ctx, a->id, &m);
    if (err != GIII_OK) {
        return err;
    }
    a->cam_open = true;
    return new_handle(a, H_CAM, a);
}

static int32_t x_cam_copy(int32_t cam, int32_t frame, int32_t x, int32_t y, int32_t w, int32_t h,
                          int32_t fmt, uint8_t *dst, uint32_t cap)
{
    app_t *a = cur();
    void *obj = NULL;
    giii_err_t err = get_obj(a, cam, H_CAM, &obj);
    if (err != GIII_OK) {
        return err;
    }
    if (dst == NULL || frame < 0 || frame > 0xFFFF || x < 0 || y < 0 || w <= 0 || h <= 0 ||
        x > 0xFFFF || y > 0xFFFF || w > 640 || h > 480 || fmt <= 0 || fmt > 255) {
        return GIII_ERR_INVALID_ARG;
    }
    const giii_wasm_host_t *hh = apph();
    giii_img_rect_t r = {(uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h};
    size_t got = 0;
    if (hh->cam_copy == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    err = hh->cam_copy(hh->ctx, a->id, (uint16_t)frame, &r, (uint8_t)fmt, dst, cap, &got);
    return err == GIII_OK ? (int32_t)got : err;
}

static int32_t x_cam_release(int32_t cam, int32_t frame)
{
    app_t *a = cur();
    void *obj = NULL;
    giii_err_t err = get_obj(a, cam, H_CAM, &obj);
    if (err != GIII_OK) {
        return err;
    }
    const giii_wasm_host_t *hh = apph();
    if (hh->cam_release == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    return frame >= 0 && frame <= 0xFFFF ? hh->cam_release(hh->ctx, a->id, (uint16_t)frame)
                                         : GIII_ERR_INVALID_ARG;
}

static int32_t x_cam_close(int32_t cam)
{
    return close_handle(cam, H_CAM);
}

static int32_t x_sensor_open(const char *kind, int32_t hz)
{
    static const char *const kinds[] = {"accel", "gyro",      "mag",
                                        "light", "proximity", "orientation"};
    app_t *a = cur();
    const giii_lua_host_t *s = svc();
    if (a == NULL || s->sensor_open == NULL || s->sensor_read == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    int k = -1;
    for (int i = 0; kind != NULL && i < 6; i++) {
        if (strcmp(kind, kinds[i]) == 0) {
            k = i + 1; /* GIII_SENSOR_ACCEL = 1 ... */
        }
    }
    if (k < 0 || hz < 1 || hz > 400) {
        return GIII_ERR_INVALID_ARG;
    }
    uint16_t sub = 0;
    giii_err_t err = s->sensor_open(s->ctx, a->id, (uint8_t)k, (uint16_t)hz, &sub);
    return err != GIII_OK ? err : new_handle(a, H_SENSOR, (void *)(uintptr_t)sub);
}

static int32_t x_sensor_read(int32_t h, giii_native_sample_t *out)
{
    app_t *a = cur();
    void *obj = NULL;
    giii_err_t err = get_obj(a, h, H_SENSOR, &obj);
    if (err != GIII_OK) {
        return err;
    }
    if (out == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    const giii_lua_host_t *s = svc();
    giii_sensor_sample_t smp;
    memset(&smp, 0, sizeof(smp));
    if (s->sensor_read == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    err = s->sensor_read(s->ctx, a->id, (uint16_t)(uintptr_t)obj, &smp);
    if (err == GIII_OK) {
        memcpy(out->v, smp.v, sizeof(out->v));
        out->quality = smp.quality;
        out->missed = smp.missed;
        out->t_us = smp.t_us;
    }
    return err;
}

static int32_t x_sensor_close(int32_t h)
{
    return close_handle(h, H_SENSOR);
}

static int32_t x_save_write(const char *slot, const void *data, uint32_t len)
{
    app_t *a = cur();
    const giii_lua_host_t *s = svc();
    if (a == NULL || s->save_write == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (slot == NULL || data == NULL || len > MAX_SAVE) {
        return GIII_ERR_INVALID_ARG;
    }
    return s->save_write(s->ctx, a->id, slot, data, len);
}

static int32_t x_save_read(const char *slot, void *buf, uint32_t cap)
{
    app_t *a = cur();
    const giii_lua_host_t *s = svc();
    if (a == NULL || s->save_read == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (slot == NULL || buf == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    size_t got = 0;
    giii_err_t err = s->save_read(s->ctx, a->id, slot, buf, cap, &got);
    return err == GIII_OK ? (int32_t)got : err;
}

static int32_t x_save_remove(const char *slot)
{
    app_t *a = cur();
    const giii_lua_host_t *s = svc();
    if (a == NULL || s->save_remove == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    return slot != NULL ? s->save_remove(s->ctx, a->id, slot) : GIII_ERR_INVALID_ARG;
}

/* --- the expert API ------------------------------------------------------------------------- */

static int32_t x_task_create(void (*fn)(void *), void *arg, uint32_t stack, int32_t prio)
{
    app_t *a = cur();
    const giii_native_loader_t *l = s_rt != NULL ? s_rt->loader : NULL;
    if (a == NULL || l == NULL || l->task_start == NULL || l->task_join == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (fn == NULL || stack < 2048 || stack > 32768 || prio < 1 || prio > 10 || a->stop_tasks) {
        return GIII_ERR_INVALID_ARG;
    }
    int slot = -1;
    for (int i = 0; i < GIII_NATIVE_MAX_TASKS && slot < 0; i++) {
        if (a->tasks[i] == NULL) {
            slot = i;
        }
    }
    if (slot < 0) {
        return GIII_ERR_NO_SPACE;
    }
    if (!charge(a, stack)) {
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = l->task_start(l->ctx, fn, arg, stack, prio, a, &a->tasks[slot]);
    if (err != GIII_OK) {
        uncharge(a, stack);
        a->tasks[slot] = NULL;
        return err;
    }
    a->task_stack[slot] = stack;
    a->st.tasks++;
    return slot;
}

static int32_t x_task_should_stop(void)
{
    app_t *a = cur();
    return a == NULL || a->stop_tasks;
}

static void *x_dma_alloc(uint32_t bytes)
{
    app_t *a = cur();
    return a != NULL && a->rt->loader->dma_alloc != NULL ? heap_alloc(a, bytes, true) : NULL;
}

static void x_dma_free(void *p)
{
    x_free(p);
}

static int32_t x_provide(const char *name, uint32_t version, const void *ops)
{
    app_t *a = cur();
    if (a == NULL || name == NULL || ops == NULL || strnlen(name, 32) >= 32 || name[0] == '\0') {
        return GIII_ERR_INVALID_ARG;
    }
    int free_slot = -1;
    for (int i = 0; i < GIII_NATIVE_MAX_PROVIDERS; i++) {
        if (s_rt->providers[i].used && strcmp(s_rt->providers[i].name, name) == 0) {
            return GIII_ERR_EXISTS;
        }
        if (!s_rt->providers[i].used && free_slot < 0) {
            free_slot = i;
        }
    }
    if (free_slot < 0) {
        return GIII_ERR_NO_SPACE;
    }
    typeof(s_rt->providers[0]) *p = &s_rt->providers[free_slot];
    memset(p, 0, sizeof(*p));
    p->used = true;
    (void)snprintf(p->name, sizeof(p->name), "%s", name);
    p->version = version;
    p->ops = ops;
    p->owner = a;
    return GIII_OK;
}

static const void *x_use(const char *name, uint32_t min_version)
{
    app_t *a = cur();
    if (a == NULL || name == NULL) {
        return NULL;
    }
    for (int i = 0; i < GIII_NATIVE_MAX_PROVIDERS; i++) {
        typeof(s_rt->providers[0]) *p = &s_rt->providers[i];
        app_t *owner = p->owner;
        if (p->used && strcmp(p->name, name) == 0 && p->version >= min_version && owner != a &&
            !owner->zombie) {
            if (!a->uses[i]) {
                a->uses[i] = true; /* the provider stays loaded while this app runs */
                p->refs++;
                a->st.providers_used++;
            }
            return p->ops;
        }
    }
    return NULL;
}

/* --- the export table (sdk/native/symbols.txt, same order) ------------------------------------ */

/* 18.1.3 (CI) and 18.1.8 disagree on braces inside a macro. */
/* clang-format off */
#define F(name, fn) {#name, (void *)(fn), 0, false}
#define X(name, fn) {#name, (void *)(fn), 0, true}
/* clang-format on */

static const giii_native_export_t k_exports[] = {
    F(giii_abi_version, x_abi_version),
    F(giii_log, x_log),
    F(giii_time_us, x_time_us),
    F(giii_feature, x_feature),
    F(giii_exit, x_exit),
    F(giii_gfx_size, x_gfx_size),
    F(giii_gfx_submit, x_gfx_submit),
    F(giii_gfx_surface, x_gfx_surface),
    F(giii_gfx_present, x_gfx_present),
    F(giii_sprite_create, x_sprite_create),
    F(giii_sprite_destroy, x_sprite_destroy),
    F(giii_pcm_open, x_pcm_open),
    F(giii_pcm_write, x_pcm_write),
    F(giii_pcm_close, x_pcm_close),
    F(giii_mic_open, x_mic_open),
    F(giii_mic_read, x_mic_read),
    F(giii_mic_close, x_mic_close),
    F(giii_cam_open, x_cam_open),
    F(giii_cam_copy, x_cam_copy),
    F(giii_cam_release, x_cam_release),
    F(giii_cam_close, x_cam_close),
    F(giii_sensor_open, x_sensor_open),
    F(giii_sensor_read, x_sensor_read),
    F(giii_sensor_close, x_sensor_close),
    F(giii_save_write, x_save_write),
    F(giii_save_read, x_save_read),
    F(giii_save_remove, x_save_remove),
    F(malloc, x_malloc),
    F(calloc, x_calloc),
    F(realloc, x_realloc),
    F(free, x_free),
    F(memcpy, memcpy),
    F(memmove, memmove),
    F(memset, memset),
    F(memcmp, memcmp),
    F(strlen, strlen),
    F(strcmp, strcmp),
    F(strncmp, strncmp),
    F(strchr, strchr),
    F(strrchr, strrchr),
    F(strcpy, strcpy),
    F(strncpy, strncpy),
    F(snprintf, snprintf),
    F(vsnprintf, vsnprintf),
    F(sinf, sinf),
    F(cosf, cosf),
    F(tanf, tanf),
    F(atan2f, atan2f),
    F(sqrtf, sqrtf),
    F(powf, powf),
    F(expf, expf),
    F(logf, logf),
    F(floorf, floorf),
    F(ceilf, ceilf),
    F(fabsf, fabsf),
    F(fmodf, fmodf),
    F(sin, sin),
    F(cos, cos),
    F(sqrt, sqrt),
    F(pow, pow),
    F(floor, floor),
    F(ceil, ceil),
    F(fabs, fabs),
    F(fmod, fmod),
    X(giii_task_create, x_task_create),
    X(giii_task_should_stop, x_task_should_stop),
    X(giii_dma_alloc, x_dma_alloc),
    X(giii_dma_free, x_dma_free),
    X(giii_provide, x_provide),
    X(giii_use, x_use),
};

#define EXPORTS (sizeof(k_exports) / sizeof(k_exports[0]))

const giii_native_export_t *giii_native_exports(size_t *count)
{
    *count = EXPORTS;
    return k_exports;
}

uint16_t giii_native_abi_minor(void)
{
    return GIII_NATIVE_ABI_MINOR;
}

void *giii_native_symbol(const char *name, bool expert)
{
    for (size_t i = 0; name != NULL && i < EXPORTS; i++) {
        if (k_exports[i].expert == expert && strcmp(k_exports[i].name, name) == 0) {
            return k_exports[i].addr;
        }
    }
    return NULL;
}

bool giii_native_symbols_hash(uint16_t minor, uint8_t out[16])
{
    if (minor > GIII_NATIVE_ABI_MINOR) {
        return false;
    }
    giii_sha256_t h;
    giii_sha256_init(&h);
    for (size_t i = 0; i < EXPORTS; i++) {
        if (!k_exports[i].expert && k_exports[i].since_minor <= minor) {
            giii_sha256_update(&h, k_exports[i].name, strlen(k_exports[i].name));
            giii_sha256_update(&h, "\n", 1);
        }
    }
    uint8_t full[GIII_SHA256_LEN];
    giii_sha256_final(&h, full);
    memcpy(out, full, 16);
    return true;
}

/* --- runtime adapter -------------------------------------------------------------------------- */

static giii_err_t validate(void *ctx, const giii_app_desc_t *app, char *why, size_t why_len)
{
    giii_native_runtime_t *rt = ctx;
    giii_native_info_t info;
    return giii_native_inspect(app->image, app->image_size, &rt->limits, &info, why, why_len);
}

static void set_error(app_t *a, const char *msg)
{
    (void)snprintf(a->st.last_error, sizeof(a->st.last_error), "%s", msg);
    const giii_wasm_host_t *h = apph();
    if (h->log != NULL) {
        h->log(h->ctx, a->id, 3, msg, strlen(msg));
    }
}

static giii_err_t create(void *ctx, giii_app_instance_t *inst, void **state)
{
    giii_native_runtime_t *rt = ctx;
    const giii_app_desc_t *d = inst->desc;
    char why[160] = "";
    giii_native_info_t info;
    giii_err_t err =
        giii_native_inspect(d->image, d->image_size, &rt->limits, &info, why, sizeof(why));
    if (err != GIII_OK) {
        return err;
    }
    if ((inst->perms_granted & GIII_PERM_NATIVE) == 0) {
        return GIII_ERR_DENIED; /* no Native Trust for this package */
    }
    if ((info.expert || info.uses_expert) &&
        (inst->perms_granted & GIII_PERM_EXPERIMENTAL_API) == 0) {
        return GIII_ERR_DENIED; /* the expert API needs the "experimental" permission */
    }
    if (rt->host->disabled != NULL && rt->host->disabled(rt->host->ctx, d->id)) {
        return GIII_ERR_DENIED; /* it crashed the device before: reinstall or re-enable it */
    }
    app_t *a = calloc(1, sizeof(*a));
    if (a == NULL) {
        return GIII_ERR_NO_MEM;
    }
    a->rt = rt;
    a->id = inst->id;
    a->alive = true;
    (void)snprintf(a->pkg, sizeof(a->pkg), "%s", d->id);
    a->heap.next = a->heap.prev = &a->heap;
    (void)giii_htable_init(&a->handles, a->slots, HANDLES);
    a->code_charge = info.text_bytes + info.data_bytes;
    if (!charge(a, a->code_charge)) {
        free(a);
        return GIII_ERR_NO_MEM;
    }
    if (rt->host->running != NULL) {
        rt->host->running(rt->host->ctx, a->pkg, true); /* cleared when it ends cleanly */
        a->guarded = true;
    }
    giii_native_main_fn entry = NULL;
    err = rt->loader->load(rt->loader->ctx, d->image, d->image_size, &a->module, &entry, why,
                           sizeof(why));
    if (err == GIII_OK) {
        app_t *prev = s_current;
        s_current = a;
        a->app = entry();
        s_current = prev;
        if (a->app == NULL || a->app->on_event == NULL) {
            (void)snprintf(why, sizeof(why), "giii_native_main returned no event handler");
            err = GIII_ERR_INCOMPATIBLE;
        }
    }
    if (err != GIII_OK) {
        set_error(a, why);
        finish(a);
        return err;
    }
    *state = a;
    return GIII_OK;
}

static giii_err_t deliver(void *ctx, giii_app_instance_t *inst, void *state, const giii_event_t *ev)
{
    giii_native_runtime_t *rt = ctx;
    app_t *a = state;
    giii_native_event_t e = {
        .type = ev->type, .a = ev->a, .b = ev->b, .handle = ev->handle, .t_us = ev->t_us};
    int64_t t0 = now_us();
    app_t *prev = s_current;
    s_current = a;
    int32_t r = a->app->on_event(&e);
    s_current = prev;
    uint32_t dt = (uint32_t)(now_us() - t0);
    a->st.events++;
    a->st.exec_us += dt;
    if (dt > a->st.max_event_us) {
        a->st.max_event_us = dt;
    }
    if (a->exiting && ev->type != GIII_EVT_STOP) {
        giii_sup_stop(rt->sup, inst->id, a->exit_code == 0 ? GIII_OK : GIII_ERR_IO);
        return GIII_OK;
    }
    if (r != 0 && ev->type != GIII_EVT_STOP) {
        char msg[64];
        (void)snprintf(msg, sizeof(msg), "on_event(%u) returned %ld", (unsigned)ev->type, (long)r);
        set_error(a, msg);
        return GIII_ERR_IO;
    }
    return GIII_OK;
}

static giii_err_t interrupt(void *ctx, giii_app_instance_t *inst, void *state)
{
    (void)ctx;
    (void)inst;
    (void)state;
    return GIII_ERR_UNSUPPORTED; /* native code cannot be interrupted */
}

static bool provider_in_use(const app_t *a)
{
    for (int i = 0; i < GIII_NATIVE_MAX_PROVIDERS; i++) {
        if (a->rt->providers[i].used && a->rt->providers[i].owner == a &&
            a->rt->providers[i].refs > 0) {
            return true;
        }
    }
    return false;
}

static app_t *app_by_owner(giii_native_runtime_t *rt, giii_owner_t id)
{
    giii_app_instance_t *inst = rt->sup != NULL ? giii_sup_app(rt->sup, id) : NULL;
    return inst != NULL && inst->runtime == &rt->runtime ? inst->rt_state : NULL;
}

/* Frees everything the app holds and unloads its code (when nothing needs it anymore). */
static void finish(app_t *a)
{
    giii_native_runtime_t *rt = a->rt;
    /* tasks first: code must not be unloaded under a running task */
    a->stop_tasks = true;
    for (int i = 0; i < GIII_NATIVE_MAX_TASKS; i++) {
        if (a->tasks[i] == NULL) {
            continue;
        }
        if (!rt->loader->task_join(rt->loader->ctx, a->tasks[i], rt->task_stop_ms)) {
            char why[128];
            (void)snprintf(why, sizeof(why), "native app %s: a task did not stop", a->pkg);
            set_error(a, why);
            if (rt->host->reboot_recovery != NULL) {
                rt->host->reboot_recovery(rt->host->ctx, why); /* does not return on the device */
            }
            a->zombie = true; /* keep everything rather than unload running code */
            for (int k = 0; k < GIII_NATIVE_MAX_PROVIDERS; k++) {
                if (rt->stuck[k] == NULL || rt->stuck[k] == a) {
                    rt->stuck[k] = a; /* giii_native_poll tries again */
                    break;
                }
            }
            return;
        }
        a->tasks[i] = NULL;
        uncharge(a, a->task_stack[i]);
        a->task_stack[i] = 0;
    }
    /* providers this app offers: stop the users, unload when the last one is gone */
    if (provider_in_use(a)) {
        a->zombie = true;
        for (uint16_t k = 0; rt->sup != NULL && k < rt->sup->cfg.max_apps; k++) {
            app_t *u = app_by_owner(rt, rt->sup->apps[k].id);
            for (int i = 0; u != NULL && u != a && i < GIII_NATIVE_MAX_PROVIDERS; i++) {
                if (u->uses[i] && rt->providers[i].owner == a) {
                    (void)giii_sup_stop(rt->sup, u->id, GIII_ERR_CANCELLED);
                }
            }
        }
        return;
    }
    for (int i = 0; i < GIII_NATIVE_MAX_PROVIDERS; i++) {
        if (rt->providers[i].used && rt->providers[i].owner == a) {
            rt->providers[i].used = false;
        }
    }
    for (uint16_t i = 0; i < HANDLES; i++) {
        if (a->slots[i].used) {
            free_object(a, a->slots[i].type, a->slots[i].object);
            a->slots[i].used = false;
        }
    }
    /* providers this app used: let go; a provider waiting for its last user unloads now */
    for (int i = 0; i < GIII_NATIVE_MAX_PROVIDERS; i++) {
        if (!a->uses[i]) {
            continue;
        }
        a->uses[i] = false;
        app_t *owner = rt->providers[i].owner;
        if (rt->providers[i].refs > 0) {
            rt->providers[i].refs--;
        }
        if (owner != NULL && owner->zombie && rt->providers[i].refs == 0 &&
            !provider_in_use(owner)) {
            owner->zombie = false;
            finish(owner);
        }
    }
    lock();
    while (a->heap.next != &a->heap) {
        blk_release(a, a->heap.next);
    }
    unlock();
    if (a->module != NULL) {
        rt->loader->unload(rt->loader->ctx, a->module);
        a->module = NULL;
    }
    uncharge(a, a->code_charge);
    if (a->guarded && rt->host->running != NULL) {
        rt->host->running(rt->host->ctx, a->pkg, false); /* ended cleanly: no crash mark */
    }
    const giii_wasm_host_t *h = apph();
    if (h->app_exit != NULL) {
        h->app_exit(h->ctx, a->id);
    }
    rt->last_exit = a->st;
    free(a);
}

static void destroy(void *ctx, giii_app_instance_t *inst, void *state)
{
    (void)ctx;
    (void)inst;
    app_t *a = state;
    if (a != NULL) {
        a->alive = false; /* the supervisor already reclaimed the budget */
        finish(a);
    }
}

giii_err_t giii_native_runtime_init(giii_native_runtime_t *rt, giii_supervisor_t *sup,
                                    const giii_native_host_t *host,
                                    const giii_native_loader_t *loader)
{
    if (rt == NULL || host == NULL || loader == NULL || loader->load == NULL ||
        loader->unload == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(rt, 0, sizeof(*rt));
    rt->sup = sup;
    rt->host = host;
    rt->loader = loader;
    giii_native_default_limits(&rt->limits);
    rt->task_stop_ms = 500;
    rt->runtime.name = "native-elf";
    rt->runtime.isolated = false;
    rt->runtime.interruptible = false;
    rt->runtime.validate = validate;
    rt->runtime.create = create;
    rt->runtime.deliver = deliver;
    rt->runtime.interrupt = interrupt;
    rt->runtime.destroy = destroy;
    rt->runtime.ctx = rt;
    s_rt = rt;
    return GIII_OK;
}

void giii_native_poll(giii_native_runtime_t *rt)
{
    for (int k = 0; k < GIII_NATIVE_MAX_PROVIDERS; k++) {
        app_t *a = rt->stuck[k];
        if (a == NULL) {
            continue;
        }
        bool gone = true;
        for (int i = 0; i < GIII_NATIVE_MAX_TASKS && gone; i++) {
            gone = a->tasks[i] == NULL || rt->loader->task_join(rt->loader->ctx, a->tasks[i], 0);
        }
        if (gone) {
            rt->stuck[k] = NULL;
            a->zombie = false;
            finish(a);
        }
    }
}

giii_err_t giii_native_stats(giii_native_runtime_t *rt, giii_owner_t app, giii_native_stats_t *out)
{
    app_t *a = app_by_owner(rt, app);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    *out = a->st;
    return GIII_OK;
}

void giii_native_task_body(void *app, void (*fn)(void *), void *arg)
{
    (void)app; /* the loader's task_app() already maps this task to `app` */
    fn(arg);
}
