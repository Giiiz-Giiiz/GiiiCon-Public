#include "giii/wasm/runtime.h"
#include "giii/wasm/network.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/bus.h"
#include "giii/core/handle.h"
#include "wasm_export.h"

#define DEFAULT_FUEL 4000000u
#define DEFAULT_MAX_MODULE (2u << 20)
#define DEFAULT_STACK (16u * 1024u)
#define HANDLES 24
#define MAX_SPRITE_PIXELS (256 * 256)
#define MAX_PCM_FRAMES 4096

enum { H_SPRITE = 1, H_PCM = 2, H_CAM = 3, H_SENSOR = 4, H_MIC = 5, H_BUS = 6 };

/* --- budgeted allocator: every WAMR allocation belongs to the app being worked on ---------- */

typedef struct app app_t;

typedef struct {
    app_t *app;
    uint32_t size;
    uint32_t magic;
    uint64_t pad; /* keeps the payload 16-byte aligned (linear memory wants >= 8) */
} hdr_t;

#define MAGIC 0x57A5A11Cu

struct app {
    giii_wasm_runtime_t *rt;
    giii_owner_t id;
    bool alive; /* the supervisor still knows this owner */
    uint8_t *image;
    wasm_module_t module;
    wasm_module_inst_t inst;
    wasm_exec_env_t env;
    wasm_function_inst_t on_event, on_start;
    giii_htable_t handles;
    giii_handle_slot_t slots[HANDLES];
    bool exiting;
    int32_t exit_code;
    bool cam_open;
    uint32_t live_allocs;
    giii_wasm_stats_t st;
};

typedef struct {
    giii_canvas_t canvas;
    uint16_t *px;
    uint32_t bytes;
} sprite_t;

typedef struct {
    void *stream;
    uint8_t channels;
} pcm_t;

static app_t *s_current; /* WAMR runs on one task: the app whose work is in progress */
static bool s_wamr_ready;

static bool charge(app_t *a, uint32_t bytes)
{
    if (a == NULL) {
        return true; /* runtime-global allocation (natives table, loader scratch) */
    }
    if (a->alive && a->rt->sup != NULL &&
        giii_sup_mem_charge(a->rt->sup, a->id, bytes) != GIII_OK) {
        return false;
    }
    a->st.mem_bytes += bytes;
    if (a->st.mem_bytes > a->st.mem_peak) {
        a->st.mem_peak = a->st.mem_bytes;
    }
    return true;
}

static void uncharge(app_t *a, uint32_t bytes)
{
    if (a == NULL) {
        return;
    }
    if (a->alive && a->rt->sup != NULL) {
        giii_sup_mem_uncharge(a->rt->sup, a->id, bytes);
    }
    a->st.mem_bytes = bytes > a->st.mem_bytes ? 0 : a->st.mem_bytes - bytes;
}

static void *w_malloc(mem_alloc_usage_t usage, unsigned int size)
{
    (void)usage;
    /* the header must not wrap the size (32-bit size_t); written so a 64-bit build does not
     * see an always-false comparison */
    if (sizeof(hdr_t) + (size_t)size < (size_t)size || !charge(s_current, size)) {
        return NULL; /* over the app's budget: memory.grow returns -1, instantiate fails */
    }
    hdr_t *h = malloc(sizeof(hdr_t) + size);
    if (h == NULL) {
        uncharge(s_current, size);
        return NULL;
    }
    h->app = s_current;
    h->size = size;
    h->magic = MAGIC;
    if (s_current != NULL) {
        s_current->live_allocs++;
    }
    return h + 1;
}

static void w_free(mem_alloc_usage_t usage, void *p)
{
    (void)usage;
    if (p == NULL) {
        return;
    }
    hdr_t *h = (hdr_t *)p - 1;
    if (h->magic != MAGIC) {
        abort(); /* not ours: a corrupted heap is not survivable */
    }
    h->magic = 0;
    uncharge(h->app, h->size);
    if (h->app != NULL) {
        h->app->live_allocs--;
    }
    free(h);
}

static void *w_realloc(mem_alloc_usage_t usage, bool full_size_mmaped, void *p, unsigned int size)
{
    (void)full_size_mmaped;
    if (p == NULL) {
        return w_malloc(usage, size);
    }
    hdr_t *h = (hdr_t *)p - 1;
    if (sizeof(hdr_t) + (size_t)size < (size_t)size ||
        (size > h->size && !charge(h->app, size - h->size))) {
        return NULL;
    }
    hdr_t *n = realloc(h, sizeof(hdr_t) + size);
    if (n == NULL) {
        if (size > h->size) {
            uncharge(h->app, size - h->size);
        }
        return NULL;
    }
    if (size < n->size) {
        uncharge(n->app, n->size - size);
    }
    n->size = size;
    return n + 1;
}

/* --- host functions -------------------------------------------------------------------- */

static app_t *app_of(wasm_exec_env_t e)
{
    return wasm_runtime_get_custom_data(wasm_runtime_get_module_inst(e));
}

static int64_t now_us(app_t *a)
{
    return a->rt->now_us != NULL ? a->rt->now_us(a->rt->now_ctx) : 0;
}

/* Linear memory [off, off+len) or NULL (WAMR raises "out of bounds memory access": a trap). */
static void *guest(app_t *a, uint32_t off, uint32_t len)
{
    if (!wasm_runtime_validate_app_addr(a->inst, (uint64_t)off, (uint64_t)len)) {
        return NULL;
    }
    return wasm_runtime_addr_app_to_native(a->inst, (uint64_t)off);
}

giii_net_app_t *giii_wasm_network_context(wasm_exec_env_t env, giii_owner_t *owner)
{
    app_t *a = app_of(env);
    *owner = a->id;
    a->st.host_calls++;
    return a->rt->host->network;
}
void *giii_wasm_network_guest(wasm_exec_env_t env, uint32_t off, uint32_t len)
{
    return guest(app_of(env), off, len);
}

#define HOST_BEGIN(e)                                                                              \
    app_t *a = app_of(e);                                                                          \
    int64_t t0_ = now_us(a);                                                                       \
    a->st.host_calls++
#define HOST_END() a->st.host_us += (uint64_t)(now_us(a) - t0_)

static int32_t n_abi_version(wasm_exec_env_t e)
{
    (void)e;
    return GIII_WASM_ABI;
}

static void n_log(wasm_exec_env_t e, int32_t level, uint32_t ptr, uint32_t len)
{
    HOST_BEGIN(e);
    const char *s = guest(a, ptr, len > 256 ? 256 : len);
    if (s != NULL && a->rt->host->log != NULL) {
        a->rt->host->log(a->rt->host->ctx, a->id, level, s, len > 256 ? 256 : len);
    }
    HOST_END();
}

static int64_t n_time_us(wasm_exec_env_t e)
{
    return now_us(app_of(e));
}

static int32_t n_feature(wasm_exec_env_t e, uint32_t ptr, uint32_t len)
{
    HOST_BEGIN(e);
    char name[32];
    int32_t r = GIII_FEATURE_UNSUPPORTED;
    const char *s = len < sizeof(name) ? guest(a, ptr, len) : NULL;
    if (s != NULL) {
        memcpy(name, s, len);
        name[len] = '\0';
        r = a->rt->host->feature != NULL
                ? (int32_t)a->rt->host->feature(a->rt->host->ctx, a->id, name)
                : GIII_FEATURE_UNSUPPORTED;
    }
    HOST_END();
    return r;
}

static void n_exit(wasm_exec_env_t e, int32_t code)
{
    app_t *a = app_of(e);
    a->exiting = true;
    a->exit_code = code;
    wasm_runtime_set_exception(a->inst, "giii exit"); /* unwinds the app right here */
}

static int32_t n_gfx_size(wasm_exec_env_t e, int32_t which)
{
    app_t *a = app_of(e);
    giii_canvas_t *c =
        a->rt->host->surface != NULL ? a->rt->host->surface(a->rt->host->ctx, a->id) : NULL;
    if (c == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    return which == 0 ? c->w : c->h;
}

static int32_t n_sprite_create(wasm_exec_env_t e, int32_t w, int32_t h, uint32_t ptr, uint32_t len)
{
    HOST_BEGIN(e);
    int32_t r;
    /* Each side fits the canvas' int16 before multiplying, so w * h cannot wrap. */
    if (w <= 0 || h <= 0 || w > INT16_MAX || h > INT16_MAX || w * h > MAX_SPRITE_PIXELS ||
        len != (uint32_t)w * (uint32_t)h * 2) {
        r = GIII_ERR_INVALID_ARG;
    } else {
        const uint8_t *src = guest(a, ptr, len);
        sprite_t *sp = NULL;
        app_t *prev = s_current;
        s_current = a; /* host-owned, but paid from the app's budget */
        if (src != NULL) {
            sp = w_malloc(Alloc_For_Runtime, sizeof(*sp) + len);
        }
        s_current = prev;
        giii_handle_t hd = 0;
        if (src == NULL) {
            r = GIII_ERR_INVALID_ARG; /* trapped already */
        } else if (sp == NULL) {
            r = GIII_ERR_NO_MEM;
        } else {
            sp->px = (uint16_t *)(sp + 1);
            sp->bytes = len;
            memcpy(sp->px, src, len);
            giii_canvas_init(&sp->canvas, sp->px, (int16_t)w, (int16_t)h, (int16_t)w);
            giii_err_t err = giii_htable_alloc(&a->handles, H_SPRITE, a->id, sp, &hd);
            if (err != GIII_OK) {
                w_free(Alloc_For_Runtime, sp);
                r = err;
            } else {
                r = (int32_t)hd;
            }
        }
    }
    HOST_END();
    return r;
}

static void free_object(app_t *a, uint8_t type, void *obj)
{
    if (type == H_SPRITE) {
        w_free(Alloc_For_Runtime, obj);
    } else if (type == H_PCM) {
        pcm_t *p = obj;
        if (a->rt->host->pcm_close != NULL) {
            a->rt->host->pcm_close(a->rt->host->ctx, p->stream);
        }
        w_free(Alloc_For_Runtime, p);
    } else if (type == H_MIC) {
        a->rt->host->mic_close(a->rt->host->ctx, ((pcm_t *)obj)->stream);
        w_free(Alloc_For_Runtime, obj);
    } else if (type == H_SENSOR) {
        a->rt->host->sensor_close(a->rt->host->ctx, a->id, (uint16_t)(uintptr_t)obj);
    } else if (type == H_BUS) {
        const giii_wasm_host_t *host = a->rt->host;
        giii_bus_t *bus = host->bus != NULL ? host->bus(host->ctx) : NULL;
        uint32_t value = (uint32_t)(uintptr_t)obj;
        if (bus != NULL) {
            (void)giii_bus_close(bus, a->id,
                                 (giii_bus_handle_t){(uint16_t)value, (uint16_t)(value >> 16)});
        }
    } else if (type == H_CAM) {
        if (a->rt->host->cam_close != NULL) {
            a->rt->host->cam_close(a->rt->host->ctx, a->id);
        }
        a->cam_open = false;
    }
}

static int32_t close_handle(wasm_exec_env_t e, int32_t h, uint8_t type)
{
    app_t *a = app_of(e);
    void *obj = NULL;
    giii_err_t err = giii_htable_get(&a->handles, (giii_handle_t)h, type, a->id, &obj);
    if (err != GIII_OK) {
        return err;
    }
    (void)giii_htable_free(&a->handles, (giii_handle_t)h, a->id);
    free_object(a, type, obj);
    return GIII_OK;
}

static int32_t n_sprite_destroy(wasm_exec_env_t e, int32_t h)
{
    return close_handle(e, h, H_SPRITE);
}

static int32_t n_gfx_submit(wasm_exec_env_t e, uint32_t cmds, uint32_t len, uint32_t sprites,
                            uint32_t n)
{
    HOST_BEGIN(e);
    int32_t r;
    giii_canvas_t *dst =
        a->rt->host->surface != NULL ? a->rt->host->surface(a->rt->host->ctx, a->id) : NULL;
    const uint8_t *buf = guest(a, cmds, len);
    const uint32_t *hs = n <= GIII_WASM_MAX_SPRITES ? guest(a, sprites, n * 4u) : NULL;
    giii_canvas_t table[GIII_WASM_MAX_SPRITES];
    if (dst == NULL) {
        r = GIII_ERR_UNSUPPORTED;
    } else if (buf == NULL || (n > 0 && hs == NULL) || n > GIII_WASM_MAX_SPRITES) {
        r = GIII_ERR_INVALID_ARG;
    } else {
        r = GIII_OK;
        for (uint32_t i = 0; i < n && r == GIII_OK; i++) {
            uint32_t hv;
            memcpy(&hv, &hs[i], 4); /* app memory may be unaligned */
            void *obj = NULL;
            r = giii_htable_get(&a->handles, hv, H_SPRITE, a->id, &obj);
            if (r == GIII_OK) {
                table[i] = ((sprite_t *)obj)->canvas;
            }
        }
        if (r == GIII_OK) {
            giii_cmd_ctx_t cx = {
                .sprites = table, .sprite_count = (uint8_t)n, .font = a->rt->host->font};
            giii_cmd_result_t res = {0};
            r = giii_cmd_exec(dst, &cx, buf, len, &res);
            if (a->rt->host->present != NULL && !giii_rect_empty(res.damage)) {
                a->rt->host->present(a->rt->host->ctx, a->id, res.damage);
            }
            if (r == GIII_OK) {
                r = (int32_t)res.executed;
            }
        }
    }
    HOST_END();
    return r;
}

static int32_t n_pcm_open(wasm_exec_env_t e, int32_t rate, int32_t ch)
{
    HOST_BEGIN(e);
    int32_t r;
    if (a->rt->host->pcm_open == NULL) {
        r = GIII_ERR_UNSUPPORTED;
    } else if (rate < 8000 || rate > 48000 || (ch != 1 && ch != 2) ||
               giii_htable_count_owner(&a->handles, a->id, H_PCM) > 0) {
        r = GIII_ERR_INVALID_ARG;
    } else {
        app_t *prev = s_current;
        s_current = a;
        pcm_t *p = w_malloc(Alloc_For_Runtime, sizeof(*p));
        s_current = prev;
        giii_handle_t hd = 0;
        r = p != NULL ? a->rt->host->pcm_open(a->rt->host->ctx, a->id, (uint32_t)rate, (uint8_t)ch,
                                              &p->stream)
                      : GIII_ERR_NO_MEM;
        if (r == GIII_OK) {
            p->channels = (uint8_t)ch;
            r = giii_htable_alloc(&a->handles, H_PCM, a->id, p, &hd);
            if (r == GIII_OK) {
                r = (int32_t)hd;
            } else {
                a->rt->host->pcm_close(a->rt->host->ctx, p->stream);
            }
        }
        if (r < 0 && p != NULL) {
            w_free(Alloc_For_Runtime, p);
        }
    }
    HOST_END();
    return r;
}

static int32_t n_pcm_write(wasm_exec_env_t e, int32_t h, uint32_t ptr, int32_t frames)
{
    HOST_BEGIN(e);
    void *obj = NULL;
    int32_t r = giii_htable_get(&a->handles, (giii_handle_t)h, H_PCM, a->id, &obj);
    if (r == GIII_OK && (frames < 0 || frames > MAX_PCM_FRAMES)) {
        r = GIII_ERR_INVALID_ARG;
    }
    if (r == GIII_OK) {
        pcm_t *p = obj;
        uint32_t bytes = (uint32_t)frames * p->channels * 2u;
        const int16_t *pcm = guest(a, ptr, bytes);
        uint32_t accepted = 0;
        r = pcm == NULL ? GIII_ERR_INVALID_ARG
                        : a->rt->host->pcm_write(a->rt->host->ctx, p->stream, pcm, (uint32_t)frames,
                                                 &accepted);
        if (r == GIII_OK) {
            r = (int32_t)accepted;
        }
    }
    HOST_END();
    return r;
}

static int32_t n_pcm_close(wasm_exec_env_t e, int32_t h)
{
    return close_handle(e, h, H_PCM);
}

static int32_t n_cam_open(wasm_exec_env_t e, int32_t w, int32_t h, int32_t fmt, int32_t fps)
{
    HOST_BEGIN(e);
    int32_t r;
    if (a->rt->host->cam_open == NULL) {
        r = GIII_ERR_UNSUPPORTED;
    } else if (a->cam_open || w <= 0 || h <= 0 || w > 640 || h > 480 || fmt <= 0 || fmt > 255 ||
               fps <= 0 || fps > 60) {
        r = a->cam_open ? GIII_ERR_BUSY : GIII_ERR_INVALID_ARG;
    } else {
        giii_cam_mode_t m = {(uint16_t)w, (uint16_t)h, (uint8_t)fmt, (uint8_t)fps};
        r = a->rt->host->cam_open(a->rt->host->ctx, a->id, &m);
        giii_handle_t hd = 0;
        if (r == GIII_OK) {
            r = giii_htable_alloc(&a->handles, H_CAM, a->id, a, &hd);
            if (r == GIII_OK) {
                a->cam_open = true;
                r = (int32_t)hd;
            } else {
                a->rt->host->cam_close(a->rt->host->ctx, a->id);
            }
        }
    }
    HOST_END();
    return r;
}

static int32_t n_cam_copy(wasm_exec_env_t e, int32_t h, int32_t frame, uint32_t req)
{
    HOST_BEGIN(e);
    void *obj = NULL;
    int32_t r = giii_htable_get(&a->handles, (giii_handle_t)h, H_CAM, a->id, &obj);
    const uint8_t *q = r == GIII_OK ? guest(a, req, 28) : NULL;
    if (r == GIII_OK && q == NULL) {
        r = GIII_ERR_INVALID_ARG;
    }
    if (r == GIII_OK) {
        uint32_t v[7];
        memcpy(v, q, sizeof(v));
        giii_img_rect_t rect = {(uint16_t)v[0], (uint16_t)v[1], (uint16_t)v[2], (uint16_t)v[3]};
        uint8_t *dst =
            (v[0] | v[1] | v[2] | v[3]) > 0xFFFF || v[4] > 255 ? NULL : guest(a, v[5], v[6]);
        size_t got = 0;
        r = dst == NULL ? GIII_ERR_INVALID_ARG
                        : a->rt->host->cam_copy(a->rt->host->ctx, a->id, (uint16_t)frame, &rect,
                                                (uint8_t)v[4], dst, v[6], &got);
        if (r == GIII_OK) {
            r = (int32_t)got;
        }
    }
    HOST_END();
    return r;
}

static int32_t n_cam_release(wasm_exec_env_t e, int32_t h, int32_t frame)
{
    app_t *a = app_of(e);
    void *obj = NULL;
    giii_err_t r = giii_htable_get(&a->handles, (giii_handle_t)h, H_CAM, a->id, &obj);
    return r == GIII_OK ? a->rt->host->cam_release(a->rt->host->ctx, a->id, (uint16_t)frame) : r;
}

static int32_t n_cam_close(wasm_exec_env_t e, int32_t h)
{
    return close_handle(e, h, H_CAM);
}

/* These additive ABI v1 imports use the same owner-scoped services as Lua. */
static int32_t n_mic_open(wasm_exec_env_t e, int32_t rate, int32_t mode)
{
    HOST_BEGIN(e);
    const giii_wasm_host_t *host = a->rt->host;
    int32_t r = GIII_ERR_UNSUPPORTED;
    if (host->mic_open != NULL && host->mic_read != NULL && host->mic_close != NULL) {
        if (rate < 8000 || rate > 48000 || mode < 1 || mode > 4) {
            r = GIII_ERR_INVALID_ARG;
        } else if (giii_htable_count_owner(&a->handles, a->id, H_MIC) != 0) {
            r = GIII_ERR_BUSY;
        } else {
            app_t *prev = s_current;
            s_current = a;
            pcm_t *p = w_malloc(Alloc_For_Runtime, sizeof(*p));
            s_current = prev;
            r = p == NULL
                    ? GIII_ERR_NO_MEM
                    : host->mic_open(host->ctx, a->id, (uint32_t)rate, (uint8_t)mode, &p->stream);
            giii_handle_t hd = 0;
            if (r == GIII_OK) {
                r = giii_htable_alloc(&a->handles, H_MIC, a->id, p, &hd);
                if (r != GIII_OK) {
                    host->mic_close(host->ctx, p->stream);
                } else {
                    r = (int32_t)hd;
                }
            }
            if (r < 0 && p != NULL) {
                w_free(Alloc_For_Runtime, p);
            }
        }
    }
    HOST_END();
    return r;
}

static int32_t n_mic_read(wasm_exec_env_t e, int32_t h, uint32_t ptr, int32_t samples)
{
    HOST_BEGIN(e);
    void *obj = NULL;
    int32_t r = giii_htable_get(&a->handles, (giii_handle_t)h, H_MIC, a->id, &obj);
    if (r == GIII_OK && (samples <= 0 || samples > MAX_PCM_FRAMES)) {
        r = GIII_ERR_INVALID_ARG;
    }
    if (r == GIII_OK) {
        uint8_t *dst = guest(a, ptr, (uint32_t)samples * 2u);
        app_t *prev = s_current;
        s_current = a;
        int16_t *buf = dst == NULL ? NULL : w_malloc(Alloc_For_Runtime, (uint32_t)samples * 2u);
        s_current = prev;
        uint32_t got = 0;
        r = dst == NULL   ? GIII_ERR_INVALID_ARG
            : buf == NULL ? GIII_ERR_NO_MEM
                          : a->rt->host->mic_read(a->rt->host->ctx, ((pcm_t *)obj)->stream, buf,
                                                  (uint32_t)samples, &got);
        if (r == GIII_OK) {
            r = got > (uint32_t)samples ? GIII_ERR_OVERFLOW : (int32_t)got;
            if (r >= 0) {
                memcpy(dst, buf, (size_t)got * sizeof(*buf));
            }
        }
        w_free(Alloc_For_Runtime, buf);
    }
    HOST_END();
    return r;
}

static int32_t n_mic_close(wasm_exec_env_t e, int32_t h)
{
    return close_handle(e, h, H_MIC);
}

static int32_t n_sensor_open(wasm_exec_env_t e, int32_t sensor, int32_t hz)
{
    HOST_BEGIN(e);
    const giii_wasm_host_t *host = a->rt->host;
    int32_t r = GIII_ERR_UNSUPPORTED;
    if (host->sensor_open != NULL && host->sensor_read != NULL && host->sensor_close != NULL) {
        if (sensor < GIII_SENSOR_ACCEL || sensor >= GIII_SENSOR_COUNT || hz < 1 || hz > 1000) {
            r = GIII_ERR_INVALID_ARG;
        } else {
            uint16_t sub = 0;
            r = host->sensor_open(host->ctx, a->id, (uint8_t)sensor, (uint16_t)hz, &sub);
            giii_handle_t hd = 0;
            if (r == GIII_OK) {
                r = giii_htable_alloc(&a->handles, H_SENSOR, a->id, (void *)(uintptr_t)sub, &hd);
                if (r == GIII_OK) {
                    r = (int32_t)hd;
                } else {
                    host->sensor_close(host->ctx, a->id, sub);
                }
            }
        }
    }
    HOST_END();
    return r;
}

static int32_t n_sensor_read(wasm_exec_env_t e, int32_t h, uint32_t ptr)
{
    HOST_BEGIN(e);
    void *obj = NULL;
    int32_t r = giii_htable_get(&a->handles, (giii_handle_t)h, H_SENSOR, a->id, &obj);
    if (r == GIII_OK) {
        uint8_t *dst = guest(a, ptr, 32);
        giii_sensor_sample_t sample = {0};
        r = dst == NULL ? GIII_ERR_INVALID_ARG
                        : a->rt->host->sensor_read(a->rt->host->ctx, a->id,
                                                   (uint16_t)(uintptr_t)obj, &sample);
        if (r == GIII_OK) {
            /* Fixed 32-byte wire layout; never copy compiler padding across the ABI. */
            memset(dst, 0, 32);
            dst[0] = sample.sensor;
            dst[1] = sample.quality;
            dst[2] = sample.flags;
            memcpy(dst + 4, &sample.missed, 4);
            memcpy(dst + 8, &sample.t_us, 8);
            memcpy(dst + 16, sample.v, 16);
        }
    }
    HOST_END();
    return r;
}

static int32_t n_sensor_close(wasm_exec_env_t e, int32_t h)
{
    return close_handle(e, h, H_SENSOR);
}

static bool slot_name(app_t *a, uint32_t ptr, uint32_t len, char slot[33])
{
    if (len == 0 || len > 24) {
        return false;
    }
    const char *src = guest(a, ptr, len);
    if (src == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < len; i++) {
        char c = src[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    memcpy(slot, src, len);
    slot[len] = '\0';
    return true;
}

static int32_t n_save_write(wasm_exec_env_t e, uint32_t name, uint32_t n, uint32_t ptr,
                            uint32_t len)
{
    HOST_BEGIN(e);
    char slot[33];
    int32_t r = GIII_ERR_INVALID_ARG;
    if (slot_name(a, name, n, slot) && len <= 65536) {
        const void *buf = guest(a, ptr, len);
        r = buf == NULL ? GIII_ERR_INVALID_ARG
            : a->rt->host->save_write == NULL
                ? GIII_ERR_UNSUPPORTED
                : a->rt->host->save_write(a->rt->host->ctx, a->id, slot, buf, len);
    }
    HOST_END();
    return r;
}

static int32_t n_save_read(wasm_exec_env_t e, uint32_t name, uint32_t n, uint32_t ptr, uint32_t cap)
{
    HOST_BEGIN(e);
    char slot[33];
    int32_t r = GIII_ERR_INVALID_ARG;
    if (slot_name(a, name, n, slot) && cap <= 65536) {
        void *buf = guest(a, ptr, cap);
        size_t got = 0;
        r = buf == NULL ? GIII_ERR_INVALID_ARG
            : a->rt->host->save_read == NULL
                ? GIII_ERR_UNSUPPORTED
                : a->rt->host->save_read(a->rt->host->ctx, a->id, slot, buf, cap, &got);
        if (r == GIII_OK) {
            r = got > cap ? GIII_ERR_OVERFLOW : (int32_t)got;
        }
    }
    HOST_END();
    return r;
}

static int32_t n_save_remove(wasm_exec_env_t e, uint32_t name, uint32_t n)
{
    HOST_BEGIN(e);
    char slot[33];
    int32_t r = !slot_name(a, name, n, slot) ? GIII_ERR_INVALID_ARG
                : a->rt->host->save_remove == NULL
                    ? GIII_ERR_UNSUPPORTED
                    : a->rt->host->save_remove(a->rt->host->ctx, a->id, slot);
    HOST_END();
    return r;
}

/* USB leases and the external Bus Broker: always scoped to the launching owner. */
static giii_bus_t *app_bus(app_t *a, giii_err_t *err)
{
    const giii_wasm_host_t *host = a->rt->host;
    giii_bus_t *bus = host->bus != NULL ? host->bus(host->ctx) : NULL;
    giii_app_instance_t *inst = a->rt->sup != NULL ? giii_sup_app(a->rt->sup, a->id) : NULL;
    *err = bus == NULL                                                       ? GIII_ERR_UNSUPPORTED
           : inst == NULL || !(inst->perms_granted & GIII_PERM_EXTERNAL_BUS) ? GIII_ERR_DENIED
                                                                             : GIII_OK;
    return *err == GIII_OK ? bus : NULL;
}

static int32_t n_bus_open(wasm_exec_env_t e, uint32_t ptr)
{
    HOST_BEGIN(e);
    /* 32-byte request: port[4], fn,naddr,pins,reserved, addrs[8], hz,timeout,baud,
     * power_ma:u16, modes[2]. No guest pointer crosses into the broker. */
    uint8_t *wire = guest(a, ptr, 32);
    giii_err_t err = GIII_ERR_INVALID_ARG;
    giii_bus_t *bus = app_bus(a, &err);
    int32_t result = err;
    if (wire != NULL && bus != NULL) {
        char port[5] = {0};
        memcpy(port, wire, 4);
        giii_bus_req_t req = {.port = port, .fn = wire[4], .naddr = wire[5], .pins = wire[6]};
        memcpy(req.addrs, wire + 8, 8);
        memcpy(&req.hz, wire + 16, 4);
        memcpy(&req.timeout_ms, wire + 20, 4);
        memcpy(&req.baud, wire + 24, 4);
        memcpy(&req.power_ma, wire + 28, 2);
        memcpy(req.modes, wire + 30, 2);
        giii_bus_handle_t bh = {0};
        char why[160] = {0};
        result = wire[7] != 0 ? GIII_ERR_INVALID_ARG
                              : giii_bus_open(bus, a->id, &req, &bh, why, sizeof(why));
        if (result == GIII_OK) {
            giii_handle_t handle = 0;
            uint32_t value = (uint32_t)bh.idx | ((uint32_t)bh.gen << 16);
            result =
                giii_htable_alloc(&a->handles, H_BUS, a->id, (void *)(uintptr_t)value, &handle);
            if (result == GIII_OK) {
                result = (int32_t)handle;
            } else {
                (void)giii_bus_close(bus, a->id, bh);
            }
        }
    } else if (wire == NULL) {
        result = GIII_ERR_INVALID_ARG;
    }
    HOST_END();
    return result;
}

static int32_t n_bus_i2c(wasm_exec_env_t e, int32_t h, int32_t addr, uint32_t wp, uint32_t wn,
                         uint32_t rp, uint32_t rn)
{
    HOST_BEGIN(e);
    giii_err_t err;
    giii_bus_t *bus = app_bus(a, &err);
    void *obj = NULL;
    if (bus != NULL) {
        err = giii_htable_get(&a->handles, (giii_handle_t)h, H_BUS, a->id, &obj);
    }
    if (err == GIII_OK && (addr < 0 || addr > 127 || wn > 64 || rn > 64)) {
        err = GIII_ERR_INVALID_ARG;
    }
    if (err == GIII_OK) {
        const uint8_t *w = guest(a, wp, wn);
        uint8_t *r = guest(a, rp, rn);
        uint32_t value = (uint32_t)(uintptr_t)obj;
        giii_bus_handle_t bh = {(uint16_t)value, (uint16_t)(value >> 16)};
        err = w == NULL || r == NULL ? GIII_ERR_INVALID_ARG
                                     : giii_bus_i2c(bus, a->id, bh, (uint8_t)addr, w, wn, r, rn);
    }
    HOST_END();
    return err == GIII_OK ? (int32_t)rn : err;
}

static int32_t n_bus_close(wasm_exec_env_t e, int32_t h)
{
    return close_handle(e, h, H_BUS);
}

static int32_t n_usb_open(wasm_exec_env_t e, int32_t kind)
{
    HOST_BEGIN(e);
    const giii_wasm_host_t *host = a->rt->host;
    int32_t r = kind < 1 || kind > 2      ? GIII_ERR_INVALID_ARG
                : host->usb_lease == NULL ? GIII_ERR_UNSUPPORTED
                                          : host->usb_lease(host->ctx, a->id, (uint8_t)kind, true);
    HOST_END();
    return r;
}

static int32_t n_usb_close(wasm_exec_env_t e)
{
    HOST_BEGIN(e);
    const giii_wasm_host_t *host = a->rt->host;
    int32_t r = host->usb_lease == NULL ? GIII_ERR_UNSUPPORTED
                                        : host->usb_lease(host->ctx, a->id, 0, false);
    HOST_END();
    return r;
}

static int32_t n_usb_send(wasm_exec_env_t e, int32_t what, uint32_t ptr, uint32_t len)
{
    HOST_BEGIN(e);
    const giii_wasm_host_t *host = a->rt->host;
    int32_t r = GIII_ERR_INVALID_ARG;
    /* Existing host callback wire: pad=7 bytes, keys=8 bytes, MIDI=4..64 bytes. */
    if ((what == 1 && len == 7) || (what == 2 && len == 8) ||
        (what == 3 && len >= 4 && len <= 64 && len % 4 == 0)) {
        const uint8_t *data = guest(a, ptr, len);
        r = data == NULL             ? GIII_ERR_INVALID_ARG
            : host->usb_send == NULL ? GIII_ERR_UNSUPPORTED
                                     : host->usb_send(host->ctx, a->id, (uint8_t)what, data, len);
    }
    HOST_END();
    return r;
}

static int32_t n_usb_mode(wasm_exec_env_t e, uint32_t ptr, uint32_t cap)
{
    HOST_BEGIN(e);
    const giii_wasm_host_t *host = a->rt->host;
    int32_t r = GIII_ERR_UNSUPPORTED;
    if (host->usb_mode != NULL && cap <= 32) {
        const char *mode = host->usb_mode(host->ctx);
        size_t len = mode == NULL ? 0 : strlen(mode);
        uint8_t *dst = guest(a, ptr, cap);
        r = mode == NULL    ? GIII_ERR_UNAVAILABLE
            : dst == NULL   ? GIII_ERR_INVALID_ARG
            : len + 1 > cap ? GIII_ERR_OVERFLOW
                            : (int32_t)len;
        if (r >= 0) {
            memcpy(dst, mode, len + 1);
        }
    }
    HOST_END();
    return r;
}

static int32_t n_device_read(wasm_exec_env_t e, int32_t index, uint32_t ptr)
{
    HOST_BEGIN(e);
    const giii_wasm_host_t *host = a->rt->host;
    giii_devreg_t *reg = host->devices != NULL ? host->devices(host->ctx) : NULL;
    int32_t r = reg == NULL                             ? GIII_ERR_UNSUPPORTED
                : index < 0 || index >= GIII_DEVREG_MAX ? GIII_ERR_INVALID_ARG
                : !reg->e[index].used                   ? GIII_ERR_NOT_FOUND
                                                        : GIII_OK;
    if (r == GIII_OK) {
        uint8_t *dst = guest(a, ptr, 96);
        const giii_devreg_entry_t *dev = &reg->e[index];
        if (dst == NULL) {
            r = GIII_ERR_INVALID_ARG;
        } else {
            memset(dst, 0, 96);
            dst[0] = dev->source;
            dst[1] = dev->nvalue;
            memcpy(dst + 8, &dev->t_us, 8);
            memcpy(dst + 16, dev->value, 12);
            memcpy(dst + 28, dev->name, 24);
            memcpy(dst + 52, dev->feature, 32);
            memcpy(dst + 84, dev->unit, 8);
        }
    }
    HOST_END();
    return r;
}

static NativeSymbol k_natives[] = {
    // clang-format off
    GIII_WASM_NETWORK_NATIVES
    // clang-format on
    {"bus_open", (void *)n_bus_open, "(i)i", NULL},
    {"bus_i2c", (void *)n_bus_i2c, "(iiiiii)i", NULL},
    {"bus_close", (void *)n_bus_close, "(i)i", NULL},
    {"usb_open", (void *)n_usb_open, "(i)i", NULL},
    {"usb_close", (void *)n_usb_close, "()i", NULL},
    {"usb_send", (void *)n_usb_send, "(iii)i", NULL},
    {"usb_mode", (void *)n_usb_mode, "(ii)i", NULL},
    {"device_read", (void *)n_device_read, "(ii)i", NULL},
    {"mic_open", (void *)n_mic_open, "(ii)i", NULL},
    {"mic_read", (void *)n_mic_read, "(iii)i", NULL},
    {"mic_close", (void *)n_mic_close, "(i)i", NULL},
    {"sensor_open", (void *)n_sensor_open, "(ii)i", NULL},
    {"sensor_read", (void *)n_sensor_read, "(ii)i", NULL},
    {"sensor_close", (void *)n_sensor_close, "(i)i", NULL},
    {"save_read", (void *)n_save_read, "(iiii)i", NULL},
    {"save_write", (void *)n_save_write, "(iiii)i", NULL},
    {"save_remove", (void *)n_save_remove, "(ii)i", NULL},

    {"abi_version", (void *)n_abi_version, "()i", NULL},
    {"log", (void *)n_log, "(iii)", NULL},
    {"time_us", (void *)n_time_us, "()I", NULL},
    {"feature", (void *)n_feature, "(ii)i", NULL},
    {"exit", (void *)n_exit, "(i)", NULL},
    {"gfx_size", (void *)n_gfx_size, "(i)i", NULL},
    {"gfx_submit", (void *)n_gfx_submit, "(iiii)i", NULL},
    {"sprite_create", (void *)n_sprite_create, "(iiii)i", NULL},
    {"sprite_destroy", (void *)n_sprite_destroy, "(i)i", NULL},
    {"pcm_open", (void *)n_pcm_open, "(ii)i", NULL},
    {"pcm_write", (void *)n_pcm_write, "(iii)i", NULL},
    {"pcm_close", (void *)n_pcm_close, "(i)i", NULL},
    {"cam_open", (void *)n_cam_open, "(iiii)i", NULL},
    {"cam_copy", (void *)n_cam_copy, "(iii)i", NULL},
    {"cam_release", (void *)n_cam_release, "(ii)i", NULL},
    {"cam_close", (void *)n_cam_close, "(i)i", NULL},
};

#define NATIVES (sizeof(k_natives) / sizeof(k_natives[0]))

/* --- module checks ------------------------------------------------------------------------- */

static char kind_char(wasm_valkind_t k)
{
    switch (k) {
    case WASM_I32:
        return 'i';
    case WASM_I64:
        return 'I';
    case WASM_F32:
        return 'f';
    case WASM_F64:
        return 'F';
    default:
        return '?';
    }
}

static void sig_of(wasm_func_type_t t, char *out, size_t cap)
{
    size_t n = 0;
    out[n++] = '(';
    uint32_t pc = wasm_func_type_get_param_count(t);
    for (uint32_t i = 0; i < pc && n + 4 < cap; i++) {
        out[n++] = kind_char(wasm_func_type_get_param_valkind(t, i));
    }
    out[n++] = ')';
    uint32_t rc = wasm_func_type_get_result_count(t);
    for (uint32_t i = 0; i < rc && n + 2 < cap; i++) {
        out[n++] = kind_char(wasm_func_type_get_result_valkind(t, i));
    }
    out[n] = '\0';
}

static giii_err_t check_loaded(wasm_module_t m, char *why, size_t why_len)
{
    int32_t ni = wasm_runtime_get_import_count(m);
    for (int32_t i = 0; i < ni; i++) {
        wasm_import_t im;
        wasm_runtime_get_import_type(m, i, &im);
        if (im.kind != WASM_IMPORT_EXPORT_KIND_FUNC) {
            (void)snprintf(why, why_len, "import %s.%s: only functions can be imported",
                           im.module_name, im.name);
            return GIII_ERR_DENIED;
        }
        const char *want = NULL;
        for (size_t k = 0; k < NATIVES && strcmp(im.module_name, "giii") == 0; k++) {
            if (strcmp(k_natives[k].symbol, im.name) == 0) {
                want = k_natives[k].signature;
            }
        }
        char sig[24];
        sig_of(im.u.func_type, sig, sizeof(sig));
        if (want == NULL) {
            (void)snprintf(why, why_len, "import %s.%s is not part of ABI v%d", im.module_name,
                           im.name, GIII_WASM_ABI);
            return GIII_ERR_DENIED;
        }
        if (strcmp(sig, want) != 0) {
            (void)snprintf(why, why_len, "import giii.%s has signature %s, ABI v%d says %s",
                           im.name, sig, GIII_WASM_ABI, want);
            return GIII_ERR_INCOMPATIBLE;
        }
    }
    bool memory = false, event = false;
    int32_t ne = wasm_runtime_get_export_count(m);
    for (int32_t i = 0; i < ne; i++) {
        wasm_export_t ex;
        wasm_runtime_get_export_type(m, i, &ex);
        if (ex.kind == WASM_IMPORT_EXPORT_KIND_MEMORY && strcmp(ex.name, "memory") == 0) {
            memory = true;
        }
        if (ex.kind == WASM_IMPORT_EXPORT_KIND_FUNC && strcmp(ex.name, "giii_event") == 0) {
            char sig[24];
            sig_of(ex.u.func_type, sig, sizeof(sig));
            if (strcmp(sig, "(iiiiI)i") != 0) {
                (void)snprintf(why, why_len, "giii_event has signature %s, expected (iiiiI)i", sig);
                return GIII_ERR_INCOMPATIBLE;
            }
            event = true;
        }
    }
    if (!memory || !event) {
        (void)snprintf(why, why_len, "the module must export memory and giii_event");
        return GIII_ERR_INCOMPATIBLE;
    }
    return GIII_OK;
}

static giii_err_t ensure_wamr(void)
{
    if (s_wamr_ready) {
        return GIII_OK;
    }
    RuntimeInitArgs args;
    memset(&args, 0, sizeof(args));
    args.mem_alloc_type = Alloc_With_Allocator;
    args.mem_alloc_option.allocator.malloc_func = (void *)w_malloc;
    args.mem_alloc_option.allocator.realloc_func = (void *)w_realloc;
    args.mem_alloc_option.allocator.free_func = (void *)w_free;
    args.native_module_name = "giii";
    args.native_symbols = k_natives;
    args.n_native_symbols = NATIVES;
    if (!wasm_runtime_full_init(&args)) {
        return GIII_ERR_NO_MEM;
    }
    wasm_runtime_set_log_level(WASM_LOG_LEVEL_ERROR); /* refusals are reported through `why` */
    s_wamr_ready = true;
    return GIII_OK;
}

giii_err_t giii_wasm_check_module(giii_wasm_runtime_t *rt, const uint8_t *wasm, size_t len,
                                  char *why, size_t why_len)
{
    if (wasm == NULL || len < 8 || len > rt->max_module) {
        (void)snprintf(why, why_len, "module is %zu bytes (limit %u)", len,
                       (unsigned)rt->max_module);
        return GIII_ERR_INVALID_ARG;
    }
    giii_err_t err = ensure_wamr();
    if (err != GIII_OK) {
        return err;
    }
    uint8_t *copy = malloc(len); /* the loader may keep pointers into its buffer */
    if (copy == NULL) {
        return GIII_ERR_NO_MEM;
    }
    memcpy(copy, wasm, len);
    char ebuf[128];
    app_t *prev = s_current;
    s_current = NULL;
    wasm_module_t m = wasm_runtime_load(copy, (uint32_t)len, ebuf, sizeof(ebuf));
    if (m == NULL) {
        (void)snprintf(why, why_len, "not a valid module: %s", ebuf);
        err = GIII_ERR_CORRUPT;
    } else {
        err = check_loaded(m, why, why_len);
        wasm_runtime_unload(m);
    }
    s_current = prev;
    free(copy);
    return err;
}

/* --- runtime adapter ------------------------------------------------------------------------- */

static giii_err_t validate(void *ctx, const giii_app_desc_t *app, char *why, size_t why_len)
{
    return giii_wasm_check_module(ctx, app->image, app->image_size, why, why_len);
}

static void trap(app_t *a, const char *what)
{
    a->st.traps++;
    (void)snprintf(a->st.last_trap, sizeof(a->st.last_trap), "%s", what);
    a->st.stack[0] = '\0';
    (void)wasm_runtime_dump_call_stack_to_buf(a->env, a->st.stack, sizeof(a->st.stack));
    if (a->rt->host->log != NULL) {
        char msg[200];
        int n = snprintf(msg, sizeof(msg), "trap: %s", what);
        a->rt->host->log(a->rt->host->ctx, a->id, 3, msg, n > 0 ? (size_t)n : 0);
    }
}

static void destroy_app(app_t *a)
{
    s_current = a;
    for (uint16_t i = 0; i < HANDLES; i++) {
        if (a->slots[i].used) {
            free_object(a, a->slots[i].type, a->slots[i].object);
            a->slots[i].used = false;
        }
    }
    if (a->env != NULL) {
        wasm_runtime_destroy_exec_env(a->env);
    }
    if (a->inst != NULL) {
        wasm_runtime_deinstantiate(a->inst);
    }
    if (a->module != NULL) {
        wasm_runtime_unload(a->module);
    }
    if (a->image != NULL) {
        w_free(Alloc_For_Runtime, a->image);
    }
    s_current = NULL;
    giii_net_app_owner_exit(a->rt->host->network, a->id);
    if (a->rt->host->usb_lease != NULL) {
        (void)a->rt->host->usb_lease(a->rt->host->ctx, a->id, 0, false);
    }
    if (a->rt->host->bus != NULL) {
        giii_bus_t *bus = a->rt->host->bus(a->rt->host->ctx);
        if (bus != NULL)
            giii_bus_release_owner(bus, a->id);
    }
    if (a->rt->host->app_exit != NULL) {
        a->rt->host->app_exit(a->rt->host->ctx, a->id);
    }
    a->rt->last_exit = a->st;
    free(a);
}

static giii_err_t create(void *ctx, giii_app_instance_t *inst, void **state)
{
    giii_wasm_runtime_t *rt = ctx;
    const giii_app_desc_t *d = inst->desc;
    char why[160] = "";
    giii_err_t err = giii_wasm_check_module(rt, d->image, d->image_size, why, sizeof(why));
    if (err != GIII_OK) {
        return err;
    }
    app_t *a = calloc(1, sizeof(*a));
    if (a == NULL) {
        return GIII_ERR_NO_MEM;
    }
    a->rt = rt;
    a->id = inst->id;
    a->alive = true;
    (void)giii_htable_init(&a->handles, a->slots, HANDLES);
    s_current = a;
    a->image = w_malloc(Alloc_For_Runtime, (unsigned)d->image_size);
    char ebuf[128] = "";
    if (a->image != NULL) {
        memcpy(a->image, d->image, d->image_size);
        a->module = wasm_runtime_load(a->image, (uint32_t)d->image_size, ebuf, sizeof(ebuf));
    }
    uint32_t budget = d->mem_request > d->mem_min ? d->mem_request : d->mem_min;
    uint32_t pages = budget / 65536u;
    for (int32_t i = 0; a->module != NULL && i < wasm_runtime_get_export_count(a->module); i++) {
        wasm_export_t ex;
        wasm_runtime_get_export_type(a->module, i, &ex);
        if (ex.kind == WASM_IMPORT_EXPORT_KIND_MEMORY) {
            uint32_t mod_max = wasm_memory_type_get_max_page_count(ex.u.memory_type);
            pages = mod_max < pages ? mod_max : pages; /* never more than the module asks */
        }
    }
    InstantiationArgs ia = {.default_stack_size = rt->stack_size,
                            .host_managed_heap_size = 0,
                            .max_memory_pages = pages};
    if (a->module != NULL) {
        a->inst = wasm_runtime_instantiate_ex(a->module, &ia, ebuf, sizeof(ebuf));
    }
    if (a->inst != NULL) {
        a->env = wasm_runtime_create_exec_env(a->inst, rt->stack_size);
    }
    if (a->env != NULL) {
        wasm_runtime_set_custom_data(a->inst, a);
        a->on_event = wasm_runtime_lookup_function(a->inst, "giii_event");
        a->on_start = wasm_runtime_lookup_function(a->inst, "giii_start");
    }
    s_current = NULL;
    if (a->env == NULL || a->on_event == NULL) {
        (void)snprintf(a->st.last_trap, sizeof(a->st.last_trap), "could not start: %.100s",
                       ebuf[0] ? ebuf : "out of memory (budget)");
        destroy_app(a);
        return GIII_ERR_NO_MEM;
    }
    *state = a;
    return GIII_OK;
}

/* Runs one call with the instruction budget; GIII_OK, or why the app has to stop. */
static giii_err_t call(app_t *a, wasm_function_inst_t f, uint32_t argc, uint32_t *argv)
{
    giii_wasm_runtime_t *rt = a->rt;
    s_current = a;
    wasm_runtime_set_instruction_count_limit(a->env, (int)rt->fuel_per_event);
    int64_t t0 = now_us(a);
    bool ok = wasm_runtime_call_wasm(a->env, f, argc, argv);
    uint32_t dt = (uint32_t)(now_us(a) - t0);
    s_current = NULL;
    a->st.events++;
    a->st.exec_us += dt;
    if (dt > a->st.max_event_us) {
        a->st.max_event_us = dt;
    }
    if (ok) {
        return GIII_OK;
    }
    char ex[128];
    const char *e = wasm_runtime_get_exception(a->inst);
    (void)snprintf(ex, sizeof(ex), "%s",
                   e != NULL ? e : "unknown"); /* clearing reuses the buffer */
    wasm_runtime_clear_exception(a->inst);
    if (a->exiting) {
        return GIII_ERR_CANCELLED; /* giii.exit(): a normal stop */
    }
    trap(a, ex);
    return strstr(ex, "instruction limit") != NULL ? GIII_ERR_TIMEOUT : GIII_ERR_CORRUPT;
}

static giii_err_t deliver(void *ctx, giii_app_instance_t *inst, void *state, const giii_event_t *ev)
{
    giii_wasm_runtime_t *rt = ctx;
    app_t *a = state;
    giii_err_t err = GIII_OK;
    if (ev->type == GIII_EVT_START && a->on_start != NULL) {
        uint32_t ret[1] = {0};
        err = call(a, a->on_start, 0, ret);
        if (err == GIII_OK && ret[0] != 0) {
            a->exiting = true;
            a->exit_code = (int32_t)ret[0];
            err = GIII_ERR_CANCELLED;
        }
    } else {
        uint32_t argv[6] = {ev->type,
                            (uint32_t)ev->a,
                            (uint32_t)ev->b,
                            ev->handle,
                            (uint32_t)((uint64_t)ev->t_us & 0xFFFFFFFFu),
                            (uint32_t)((uint64_t)ev->t_us >> 32)};
        err = call(a, a->on_event, 6, argv);
        if (err == GIII_OK && argv[0] != 0 && ev->type != GIII_EVT_STOP) {
            err = GIII_ERR_IO; /* the app reported a fatal error */
        }
    }
    if (err == GIII_ERR_CANCELLED) {
        giii_sup_stop(rt->sup, inst->id, a->exit_code == 0 ? GIII_OK : GIII_ERR_IO);
        return GIII_OK;
    }
    if (ev->type == GIII_EVT_STOP && err != GIII_ERR_TIMEOUT) {
        return GIII_OK; /* a stop is acknowledged even if the app's handler failed */
    }
    return err; /* any other error: the supervisor fails the app (and goes HOME) */
}

static giii_err_t interrupt(void *ctx, giii_app_instance_t *inst, void *state)
{
    (void)ctx;
    (void)inst;
    app_t *a = state;
    wasm_runtime_terminate(a->inst); /* honoured at the next instruction check */
    return GIII_OK;
}

static void destroy(void *ctx, giii_app_instance_t *inst, void *state)
{
    (void)ctx;
    (void)inst;
    app_t *a = state;
    if (a != NULL) {
        a->alive = false; /* the supervisor already reclaimed the budget */
        destroy_app(a);
    }
}

giii_err_t giii_wasm_runtime_init(giii_wasm_runtime_t *rt, giii_supervisor_t *sup,
                                  const giii_wasm_host_t *host)
{
    if (rt == NULL || host == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(rt, 0, sizeof(*rt));
    rt->sup = sup;
    rt->host = host;
    rt->fuel_per_event = DEFAULT_FUEL;
    rt->max_module = DEFAULT_MAX_MODULE;
    rt->stack_size = DEFAULT_STACK;
    rt->runtime.name = "wasm";
    rt->runtime.isolated = true;
    rt->runtime.interruptible = true;
    rt->runtime.validate = validate;
    rt->runtime.create = create;
    rt->runtime.deliver = deliver;
    rt->runtime.interrupt = interrupt;
    rt->runtime.destroy = destroy;
    rt->runtime.ctx = rt;
    return ensure_wamr();
}

giii_err_t giii_wasm_stats(giii_wasm_runtime_t *rt, giii_owner_t app, giii_wasm_stats_t *out)
{
    giii_app_instance_t *inst = rt->sup != NULL ? giii_sup_app(rt->sup, app) : NULL;
    if (inst == NULL || inst->runtime != &rt->runtime || inst->rt_state == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    *out = ((app_t *)inst->rt_state)->st;
    return GIII_OK;
}
