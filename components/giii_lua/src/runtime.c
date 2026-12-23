#include "giii/lua/runtime.h"
#include "giii/lua/network.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/bus.h"
#include "giii/core/handle.h"
#include "giii/gfx/cmd.h"
#include "giii/input/input.h"
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#define DEFAULT_STEPS 4000000u
#define DEFAULT_MAX_BUNDLE (1u << 20)
#define HOOK_EVERY 1000
#define HANDLES 24
#define BATCH_MAX ((size_t)16 * 1024)
#define MAX_SPRITE_PIXELS ((lua_Integer)256 * 256)
#define MAX_PCM_FRAMES 4096
#define MAX_MIC_SAMPLES 4096
#define MAX_SAVE ((size_t)64 * 1024)
#define MAX_TIMERS_PER_EVENT 32
#define CHUNK_FRAMES 256
#define CHECK_HEAP_CAP (8u << 20)        /* compiling a bundle to check it (not an app's budget) */
#define CAMERA_EVENT (GIII_EVT_USER + 2) /* firmware placeholder until the SDK events (#27) */

enum { H_SPRITE = 1, H_PCM = 2, H_CAM = 3, H_SENSOR = 4, H_MIC = 5 };

static const char K_HANDLERS[] = "giii.handlers";
static const char K_LOADED[] = "giii.loaded";
static const char K_TIMERS[] = "giii.timers";
static const char K_MAIN[] = "giii.main";
static const char K_LOADING[] = "giii.loading"; /* sentinel value while a module runs */

typedef struct {
    bool used;
    uint32_t id;
    int64_t due_us;
    uint32_t every_ms; /* 0 = once */
} timer_t_;

typedef struct app {
    giii_lua_runtime_t *rt;
    giii_owner_t id;
    bool alive; /* the supervisor still knows this owner */
    lua_State *L;
    uint8_t *image;
    size_t image_len;
    char entry[129];
    /* budget of the event in progress */
    uint64_t steps;
    bool over;
    volatile bool interrupted;
    bool exiting;
    int32_t exit_code;
    giii_htable_t handles;
    giii_handle_slot_t slots[HANDLES];
    bool cam_open;
    /* graphics batch (the giii_cmd encoding, #12) */
    uint8_t *batch;
    uint32_t batch_len;
    giii_handle_t batch_sprites[GIII_WASM_MAX_SPRITES];
    uint8_t nbatch_sprites;
    timer_t_ timers[GIII_LUA_MAX_TIMERS];
    uint32_t next_timer;
    giii_lua_stats_t st;
} app_t;

typedef struct {
    giii_canvas_t canvas;
    uint16_t *px;
    uint32_t bytes;
} sprite_t;

typedef struct {
    void *stream;
    uint32_t rate;
    uint8_t channels;
    float phase;
} pcm_t;

typedef struct {
    uint16_t sub;
} sensor_t;

typedef struct {
    void *stream;
} mic_t;

/* --- memory: everything is charged to the app ------------------------------------------- */

static bool over_u32(uint64_t v)
{
    return v > UINT32_MAX; /* a function, so 32-bit targets do not warn about the range */
}

static bool charge(app_t *a, size_t bytes)
{
    if (over_u32(bytes)) {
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

static void *l_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
    app_t *a = ud;
    size_t old = ptr != NULL ? osize : 0; /* for a new block osize is the object type */
    if (nsize == 0) {
        free(ptr);
        uncharge(a, old);
        return NULL;
    }
    if (nsize > old && !charge(a, nsize - old)) {
        return NULL; /* over the budget: Lua raises "not enough memory" in the app */
    }
    void *n = realloc(ptr, nsize);
    if (n == NULL) {
        if (nsize > old) {
            uncharge(a, nsize - old);
        }
        return NULL;
    }
    if (nsize < old) {
        uncharge(a, old - nsize);
    }
    return n;
}

static void *app_alloc(app_t *a, size_t bytes)
{
    if (!charge(a, bytes)) {
        return NULL;
    }
    void *p = calloc(1, bytes);
    if (p == NULL) {
        uncharge(a, bytes);
    }
    return p;
}

static void app_free(app_t *a, void *p, size_t bytes)
{
    if (p != NULL) {
        free(p);
        uncharge(a, bytes);
    }
}

/* --- small helpers ------------------------------------------------------------------------ */

static app_t *A(lua_State *L)
{
    uintptr_t v; /* LUA_EXTRASPACE is one pointer, set by open_state */
    memcpy(&v, lua_getextraspace(L), sizeof(v));
    return (app_t *)v;
}

static int64_t now_us(const app_t *a)
{
    return a->rt->now_us != NULL ? a->rt->now_us(a->rt->now_ctx) : 0;
}

static const giii_wasm_host_t *apph(const app_t *a)
{
    static const giii_wasm_host_t none = {0};
    return a->rt->host->app != NULL ? a->rt->host->app : &none;
}

/* Failure as the bindings return it: nil, "GIII_ERR_...", code (the same code WASM returns). */
static int fail(lua_State *L, giii_err_t err)
{
    lua_pushnil(L);
    lua_pushstring(L, giii_err_name(err));
    lua_pushinteger(L, err);
    return 3;
}

#define HOST_BEGIN(L)                                                                              \
    app_t *a = A(L);                                                                               \
    int64_t t0_ = now_us(a);                                                                       \
    a->st.host_calls++
#define HOST_END() a->st.host_us += (uint64_t)(now_us(a) - t0_)

static int16_t arg16(lua_State *L, int i)
{
    lua_Integer v = luaL_checkinteger(L, i);
    luaL_argcheck(L, v >= -32768 && v <= 32767, i, "out of range");
    return (int16_t)v;
}

static int16_t opt16(lua_State *L, int i, int16_t def)
{
    return lua_isnoneornil(L, i) ? def : arg16(L, i);
}

static uint16_t color_arg(lua_State *L, int i)
{
    lua_Integer v = luaL_checkinteger(L, i);
    luaL_argcheck(L, v >= 0 && v <= 0xFFFF, i, "RGB565 color expected");
    return (uint16_t)v;
}

/* --- the instruction budget ------------------------------------------------------------------ */

static void hook(lua_State *L, lua_Debug *ar)
{
    (void)ar;
    app_t *a = A(L);
    int every = lua_gethookcount(L);
    a->steps += (uint64_t)every;
    if (!a->over && (a->interrupted || a->exiting || a->steps > a->rt->steps_per_event)) {
        a->over = true;
    }
    if (a->over) {
        /* every instruction from now on raises: pcall / coroutines cannot keep the app alive */
        if (every != 1) {
            lua_sethook(L, hook, LUA_MASKCOUNT, 1);
        }
        if (L != a->L) {
            lua_sethook(a->L, hook, LUA_MASKCOUNT, 1); /* the main thread unwinds next */
        }
        (void)luaL_error(L, "%s",
                         a->exiting       ? "giii exit"
                         : a->interrupted ? "giii: stopped by the OS"
                                          : "giii: instruction budget exceeded");
    } else if (every != HOOK_EVERY) {
        lua_sethook(L, hook, LUA_MASKCOUNT, HOOK_EVERY);
    }
}

static int msgh(lua_State *L)
{
    const char *msg = lua_tostring(L, 1);
    luaL_traceback(L, L, msg != NULL ? msg : "(error object is not a string)", 1);
    return 1;
}

static void record_error(app_t *a, const char *text)
{
    a->st.errors++;
    const char *nl = strchr(text, '\n');
    size_t first = nl != NULL ? (size_t)(nl - text) : strlen(text);
    (void)snprintf(a->st.last_error, sizeof(a->st.last_error), "%.*s", (int)first, text);
    (void)snprintf(a->st.traceback, sizeof(a->st.traceback), "%s", nl != NULL ? nl + 1 : "");
    const giii_wasm_host_t *h = apph(a);
    if (h->log != NULL) {
        char msg[200];
        int n = snprintf(msg, sizeof(msg), "error: %s", a->st.last_error);
        h->log(h->ctx, a->id, 3, msg,
               n > 0 ? (size_t)(n < (int)sizeof(msg) ? n : (int)sizeof(msg) - 1) : 0);
    }
}

/*
 * Calls `fn(ud)` protected, with the event's budget. Everything that touches the Lua
 * state runs inside: even pushing an argument may raise "not enough memory".
 */
static giii_err_t protected_call(app_t *a, lua_CFunction fn, void *ud)
{
    lua_State *L = a->L;
    int64_t t0 = now_us(a);
    lua_pushcfunction(L, msgh);
    lua_pushcfunction(L, fn);
    lua_pushlightuserdata(L, ud);
    int rc = lua_pcall(L, 1, 0, -3);
    uint32_t dt = (uint32_t)(now_us(a) - t0);
    a->st.exec_us += dt;
    if (dt > a->st.max_event_us) {
        a->st.max_event_us = dt;
    }
    giii_err_t err = GIII_OK;
    if (rc != LUA_OK) {
        const char *m = lua_tostring(L, -1);
        if (!a->exiting) {
            record_error(a, m != NULL ? m : "error");
        }
        err = a->exiting                   ? GIII_ERR_CANCELLED
              : a->over && !a->interrupted ? GIII_ERR_TIMEOUT
              : a->interrupted             ? GIII_ERR_CANCELLED
              : rc == LUA_ERRMEM || (m != NULL && strstr(m, "not enough memory") != NULL)
                  ? GIII_ERR_NO_MEM
                  : GIII_ERR_CORRUPT;
        lua_pop(L, 1);
    } else if (a->exiting) {
        err = GIII_ERR_CANCELLED; /* giii.exit() caught by the app's own pcall */
    }
    lua_pop(L, 1); /* msgh */
    return err;
}

static void begin_event(app_t *a)
{
    a->steps = 0;
    a->over = false;
    lua_sethook(a->L, hook, LUA_MASKCOUNT, HOOK_EVERY);
}

/* --- the bundle ------------------------------------------------------------------------------- */

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool name_ok(const char *s, size_t n)
{
    if (n < 5 || n > 120 || strcmp(s + n - 4, ".lua") != 0) {
        return false;
    }
    size_t i = 0;
    if (n > 4 && strncmp(s, "dep:", 4) == 0) {
        i = 4;
        size_t id0 = i;
        while (i < n && s[i] != '/') {
            char c = s[i];
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
                  c == '_')) {
                return false;
            }
            i++;
        }
        if (i == id0 || i >= n) {
            return false;
        }
        i++;
    }
    if (s[i] == '/' || s[i] == '.') {
        return false;
    }
    for (; i < n; i++) {
        char c = s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                  c == '.' || c == '/';
        if (!ok || (c == '/' && (s[i + 1] == '/' || s[i + 1] == '.')) ||
            (c == '.' && i + 1 < n && s[i + 1] == '.')) {
            return false;
        }
    }
    return true;
}

typedef bool (*bundle_fn)(void *ctx, const char *name, const uint8_t *data, uint32_t len);

/* Walks the files; GIII_OK only when the whole layout is sound. */
static giii_err_t bundle_walk(const uint8_t *img, size_t len, bundle_fn fn, void *ctx, char *why,
                              size_t why_len)
{
    if (img == NULL || len < 6 || memcmp(img, "GLB1", 4) != 0) {
        (void)snprintf(why, why_len, "not a Lua bundle (GLB1)");
        return GIII_ERR_CORRUPT;
    }
    uint16_t count = (uint16_t)(img[4] | img[5] << 8);
    if (count == 0 || count > GIII_LUA_MAX_FILES) {
        (void)snprintf(why, why_len, "bundle has %u files (1..%d)", (unsigned)count,
                       GIII_LUA_MAX_FILES);
        return GIII_ERR_INVALID_ARG;
    }
    size_t off = 6;
    for (uint16_t i = 0; i < count; i++) {
        if (off + 1 > len) {
            (void)snprintf(why, why_len, "bundle truncated at file %u", (unsigned)i);
            return GIII_ERR_CORRUPT;
        }
        uint8_t nl = img[off++];
        if (off + nl + 4 > len) {
            (void)snprintf(why, why_len, "bundle truncated at file %u", (unsigned)i);
            return GIII_ERR_CORRUPT;
        }
        char name[128];
        memcpy(name, img + off, nl);
        name[nl] = '\0';
        if (memchr(name, '\0', nl) != NULL || !name_ok(name, nl)) {
            (void)snprintf(why, why_len, "bad file name in bundle: %.60s", name);
            return GIII_ERR_INVALID_ARG;
        }
        off += nl;
        uint32_t fl = rd32(img + off);
        off += 4;
        if (fl > len - off) {
            (void)snprintf(why, why_len, "%s: length past the end of the bundle", name);
            return GIII_ERR_CORRUPT;
        }
        if (fn != NULL && !fn(ctx, name, img + off, fl)) {
            return GIII_ERR_CANCELLED; /* the callback stopped (found, or refused with why) */
        }
        off += fl;
    }
    if (off != len) {
        (void)snprintf(why, why_len, "%zu bytes after the last file", len - off);
        return GIII_ERR_CORRUPT;
    }
    return GIII_OK;
}

typedef struct {
    const char *want;
    const uint8_t *data;
    uint32_t len;
    bool found;
} find_t;

static bool find_cb(void *ctx, const char *name, const uint8_t *data, uint32_t len)
{
    find_t *f = ctx;
    if (strcmp(name, f->want) == 0) {
        f->data = data;
        f->len = len;
        f->found = true;
        return false;
    }
    return true;
}

static bool bundle_find(const uint8_t *img, size_t len, const char *name, const uint8_t **data,
                        uint32_t *dlen)
{
    find_t f = {.want = name};
    char why[8];
    (void)bundle_walk(img, len, find_cb, &f, why, sizeof(why));
    *data = f.data;
    *dlen = f.len;
    return f.found;
}

bool giii_lua_bundle_begin(uint8_t *out, size_t cap, size_t *off)
{
    if (cap < 6) {
        return false;
    }
    memcpy(out, "GLB1", 4);
    out[4] = 0; /* file count, little-endian */
    out[5] = 0;
    *off = 6;
    return true;
}

bool giii_lua_bundle_add(uint8_t *out, size_t cap, size_t *off, const char *name, const void *data,
                         size_t len)
{
    size_t nl = strlen(name);
    uint16_t count = (uint16_t)(out[4] | out[5] << 8);
    if (!name_ok(name, nl) || over_u32(len) || *off + 1 + nl + 4 + len > cap ||
        count >= GIII_LUA_MAX_FILES) {
        return false;
    }
    uint8_t *p = out + *off;
    *p++ = (uint8_t)nl;
    for (size_t i = 0; i < nl; i++) {
        *p++ = (uint8_t)name[i];
    }
    for (int i = 0; i < 4; i++) {
        *p++ = (uint8_t)(len >> (8 * i));
    }
    memcpy(p, data, len);
    *off += 1 + nl + 4 + len;
    count++;
    out[4] = (uint8_t)count;
    out[5] = (uint8_t)(count >> 8);
    return true;
}

/* --- bundling files from a file system ------------------------------------------------------ */

#define MAX_DIRS 16

typedef struct {
    char path[GIII_LUA_MAX_FILES][128]; /* bundle names */
    char fs_path[GIII_LUA_MAX_FILES][200];
    uint32_t size[GIII_LUA_MAX_FILES];
    int n;
    size_t total;
    bool overflow;
    /* folders still to list (breadth first: no recursion on the OS task's small stack) */
    char dir[MAX_DIRS][200];
    char prefix[MAX_DIRS][128];
    int ndirs, next_dir, cur;
} walk_t;

static int walk_cb(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    walk_t *w = ctx;
    if (name[0] == '.') {
        return 0; /* the package manager's own files (.seal, ...) */
    }
    char sub[200], rel[128];
    int ns = snprintf(sub, sizeof(sub), "%s/%s", w->dir[w->cur], name);
    int nr = snprintf(rel, sizeof(rel), "%s%s", w->prefix[w->cur], name);
    if (ns < 0 || nr < 0 || (size_t)ns >= sizeof(sub) || (size_t)nr + 1 >= sizeof(rel)) {
        w->overflow = true; /* a path this long cannot be a bundle name anyway */
        return 1;
    }
    if (is_dir) {
        if (w->ndirs >= MAX_DIRS) {
            w->overflow = true;
            return 1;
        }
        memcpy(w->dir[w->ndirs], sub, (size_t)ns + 1);
        memcpy(w->prefix[w->ndirs], rel, (size_t)nr);
        w->prefix[w->ndirs][nr] = '/';
        w->prefix[w->ndirs][nr + 1] = '\0';
        w->ndirs++;
        return 0;
    }
    size_t nl = strlen(name);
    if (nl < 5 || strcmp(name + nl - 4, ".lua") != 0) {
        return 0; /* assets stay on disk */
    }
    if (w->n >= GIII_LUA_MAX_FILES) {
        w->overflow = true;
        return 1;
    }
    (void)snprintf(w->path[w->n], sizeof(w->path[0]), "%s", rel);
    (void)snprintf(w->fs_path[w->n], sizeof(w->fs_path[0]), "%s", sub);
    w->size[w->n] = (uint32_t)size;
    w->total += 1 + strlen(rel) + 4 + (size_t)size;
    w->n++;
    return 0;
}

static giii_err_t walk(walk_t *w, const giii_fs_t *fs, const char *dir, const char *prefix)
{
    if (w->ndirs >= MAX_DIRS) {
        w->overflow = true;
        return GIII_OK;
    }
    (void)snprintf(w->dir[w->ndirs], sizeof(w->dir[0]), "%s", dir);
    (void)snprintf(w->prefix[w->ndirs], sizeof(w->prefix[0]), "%s", prefix);
    w->ndirs++;
    giii_err_t err = GIII_OK;
    while (err == GIII_OK && !w->overflow && w->next_dir < w->ndirs) {
        w->cur = w->next_dir++;
        err = fs->list(fs->ctx, w->dir[w->cur], walk_cb, w);
    }
    return err;
}

giii_err_t giii_lua_bundle_dirs(const giii_fs_t *fs, const char *const *dirs,
                                const char *const *prefixes, int n, uint8_t **out, size_t *len,
                                char *why, size_t why_len)
{
    walk_t *w = calloc(1, sizeof(*w)); /* ~30 KB: PSRAM on the device (malloc threshold) */
    if (w == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = GIII_OK;
    for (int i = 0; i < n && err == GIII_OK; i++) {
        err = walk(w, fs, dirs[i], prefixes[i]);
    }
    if (err == GIII_OK && w->overflow) {
        (void)snprintf(why, why_len, "more than %d Lua files or %d folders", GIII_LUA_MAX_FILES,
                       MAX_DIRS);
        err = GIII_ERR_NO_SPACE;
    }
    if (err == GIII_OK && w->n == 0) {
        (void)snprintf(why, why_len, "no .lua files in %s", n > 0 ? dirs[0] : "");
        err = GIII_ERR_NOT_FOUND;
    }
    uint8_t *img = NULL;
    size_t cap = 6 + w->total, off = 0;
    if (err == GIII_OK) {
        img = malloc(cap);
        err = img != NULL && giii_lua_bundle_begin(img, cap, &off) ? GIII_OK : GIII_ERR_NO_MEM;
    }
    for (int i = 0; err == GIII_OK && i < w->n; i++) {
        uint8_t *data = malloc(w->size[i] + 1u);
        int fd = data != NULL ? fs->open(fs->ctx, w->fs_path[i], GIII_FS_READ) : GIII_ERR_NO_MEM;
        err = fd >= 0 ? giii_fs_read_all(fs, fd, data, w->size[i]) : (giii_err_t)fd;
        if (fd >= 0) {
            (void)fs->close(fs->ctx, fd);
        }
        if (err == GIII_OK && !giii_lua_bundle_add(img, cap, &off, w->path[i], data, w->size[i])) {
            (void)snprintf(why, why_len, "%s: file names must be lower case a-z 0-9 _ - . /",
                           w->path[i]);
            err = GIII_ERR_INVALID_ARG;
        }
        free(data);
    }
    free(w);
    if (err != GIII_OK) {
        free(img);
        return err;
    }
    *out = img;
    *len = off;
    return GIII_OK;
}

/* --- checking a bundle: every file compiles as text ---------------------------------------- */

typedef struct {
    size_t used;
} check_heap_t;

static void *check_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
    check_heap_t *h = ud;
    size_t old = ptr != NULL ? osize : 0;
    if (nsize == 0) {
        free(ptr);
        h->used -= old;
        return NULL;
    }
    if (nsize > old && h->used + (nsize - old) > CHECK_HEAP_CAP) {
        return NULL;
    }
    void *n = realloc(ptr, nsize);
    if (n != NULL) {
        h->used = h->used - old + nsize;
    }
    return n;
}

typedef struct {
    lua_State *L;
    const char *entry;
    bool has_entry;
    char *why;
    size_t why_len;
} compile_t;

static bool compile_cb(void *ctx, const char *name, const uint8_t *data, uint32_t len)
{
    compile_t *c = ctx;
    if (strcmp(name, c->entry) == 0) {
        c->has_entry = true;
    }
    char chunk[136];
    (void)snprintf(chunk, sizeof(chunk), "@%s", name);
    if (luaL_loadbufferx(c->L, (const char *)data, len, chunk, "t") != LUA_OK) {
        const char *m = lua_tostring(c->L, -1);
        (void)snprintf(c->why, c->why_len, "%s", m != NULL ? m : "does not compile");
        return false;
    }
    lua_pop(c->L, 1);
    return true;
}

giii_err_t giii_lua_check_bundle(giii_lua_runtime_t *rt, const uint8_t *img, size_t len,
                                 const char *entry, char *why, size_t why_len)
{
    if (len > rt->max_bundle) {
        (void)snprintf(why, why_len, "bundle is %zu bytes (limit %u)", len,
                       (unsigned)rt->max_bundle);
        return GIII_ERR_INVALID_ARG;
    }
    giii_err_t err = bundle_walk(img, len, NULL, NULL, why, why_len);
    if (err != GIII_OK) {
        return err;
    }
    check_heap_t heap = {0};
    lua_State *L = lua_newstate(check_alloc, &heap);
    if (L == NULL) {
        return GIII_ERR_NO_MEM;
    }
    compile_t c = {.L = L, .entry = entry != NULL ? entry : "", .why = why, .why_len = why_len};
    err = bundle_walk(img, len, compile_cb, &c, why, why_len);
    lua_close(L);
    if (err == GIII_ERR_CANCELLED) {
        return GIII_ERR_CORRUPT; /* a file did not compile; `why` says where */
    }
    if (err == GIII_OK && !c.has_entry) {
        (void)snprintf(why, why_len, "entry %s is not in the bundle", c.entry);
        return GIII_ERR_NOT_FOUND;
    }
    return err;
}

/* --- require: modules of this package and its bundled dependencies only -------------------- */

static bool module_path(const char *mod, char *out, size_t cap)
{
    const char *colon = strchr(mod, ':');
    size_t n = 0;
    const char *m = mod;
    if (colon != NULL) {
        size_t idl = (size_t)(colon - mod);
        if (idl == 0 || idl > 64 || idl + 6 >= cap) {
            return false;
        }
        for (size_t i = 0; i < idl; i++) {
            char c = mod[i];
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
                  c == '_')) {
                return false;
            }
        }
        n = (size_t)snprintf(out, cap, "dep:%.*s/", (int)idl, mod);
        m = colon + 1;
    }
    bool start = true;
    for (; *m != '\0'; m++) {
        char c = *m;
        if (n + 6 >= cap) {
            return false;
        }
        if (c == '.') {
            if (start) {
                return false;
            }
            out[n++] = '/';
            start = true;
            continue;
        }
        bool letter = (c >= 'a' && c <= 'z') || c == '_';
        bool digit = c >= '0' && c <= '9';
        if (!letter && !(digit && !start)) {
            return false;
        }
        out[n++] = c;
        start = false;
    }
    if (start) {
        return false;
    }
    memcpy(out + n, ".lua", 5);
    return true;
}

static int l_require(lua_State *L)
{
    app_t *a = A(L);
    const char *mod = luaL_checkstring(L, 1);
    lua_settop(L, 1);
    (void)lua_getfield(L, LUA_REGISTRYINDEX, K_LOADED); /* 2 */
    lua_getfield(L, 2, mod);                            /* 3 */
    if (lua_islightuserdata(L, 3) && lua_touserdata(L, 3) == (void *)K_LOADING) {
        return luaL_error(L, "module cycle: '%s' is required while it is still loading", mod);
    }
    if (!lua_isnil(L, 3)) {
        return 1;
    }
    lua_pop(L, 1);
    char path[140];
    if (!module_path(mod, path, sizeof(path))) {
        return luaL_error(L, "bad module name '%s' (letters, digits, _ and . only)", mod);
    }
    const uint8_t *data;
    uint32_t len;
    if (!bundle_find(a->image, a->image_len, path, &data, &len)) {
        return luaL_error(L, "module '%s' not found in this package (no %s)", mod, path);
    }
    lua_pushlightuserdata(L, (void *)K_LOADING);
    lua_setfield(L, 2, mod);
    char chunk[144];
    (void)snprintf(chunk, sizeof(chunk), "@%s", path);
    if (luaL_loadbufferx(L, (const char *)data, len, chunk, "t") != LUA_OK) {
        lua_pushnil(L);
        lua_setfield(L, 2, mod);
        return lua_error(L);
    }
    lua_pushstring(L, mod);
    if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
        lua_pushnil(L);
        lua_setfield(L, 2, mod); /* a later require tries again instead of reporting a cycle */
        return lua_error(L);
    }
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, 2, mod);
    return 1;
}

/* load() with text only: binary chunks are refused whatever mode the app passes. */
static int l_load(lua_State *L)
{
    int n = lua_gettop(L);
    luaL_checkany(L, 1);
    while (n < 2) {
        lua_pushnil(L);
        n++;
    }
    if (n >= 3) {
        lua_pushstring(L, "t");
        lua_replace(L, 3);
    } else {
        lua_pushstring(L, "t");
        n++;
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, n, LUA_MULTRET);
    return lua_gettop(L);
}

/*
 * Lua runs some code with its debug hooks off ('allowhook' = 0): finalizers (__gc), the
 * xpcall message handler of an error raised from our hook, and the __close handlers when a
 * coroutine killed by the hook is closed. The count hook cannot stop that code, so the
 * sandbox removes those three paths: no __gc, an xpcall whose handler runs after the error
 * has unwound (hooks on), and a coroutine.wrap that never closes a coroutine the OS stopped.
 */
static int l_setmetatable(lua_State *L)
{
    if (lua_type(L, 2) == LUA_TTABLE) {
        lua_pushstring(L, "__gc");
        if (lua_rawget(L, 2) != LUA_TNIL) {
            return luaL_error(L, "__gc (finalizers) is not available to apps");
        }
        lua_pop(L, 1);
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, 1);
    return 1;
}

static int xpcall_done(lua_State *L, int status, lua_KContext extra)
{
    if (status != LUA_OK && status != LUA_YIELD) {
        lua_pushvalue(L, 2); /* the handler, called with hooks on now that the error unwound */
        lua_insert(L, -2);
        (void)lua_pcall(L, 1, 1, 0); /* an error in the handler becomes the result */
        lua_pushboolean(L, 0);
        lua_insert(L, -2);
        return 2;
    }
    return lua_gettop(L) - (int)extra;
}

static int l_xpcall(lua_State *L)
{
    int n = lua_gettop(L);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushboolean(L, 1);
    lua_pushvalue(L, 1);
    lua_rotate(L, 3, 2); /* f, handler, true, f, args... */
    int status = lua_pcallk(L, n - 2, LUA_MULTRET, 0, 2, xpcall_done);
    return xpcall_done(L, status, 2);
}

/* Closing a coroutine runs its __close handlers in that thread; when the OS stopped it, its
 * hooks are off, so a close is refused until the app has unwound. */
static int l_co_close(lua_State *L)
{
    if (A(L)->over) {
        return luaL_error(L, "giii: the app is being stopped");
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
    return lua_gettop(L);
}

static const char k_wrap[] =
    "local create, resume, close, pack, unpack = coroutine.create, coroutine.resume,\n"
    "  coroutine.close, table.pack, table.unpack\n"
    "return function(f)\n"
    "  local co = create(f)\n"
    "  return function(...)\n"
    "    local r = pack(resume(co, ...))\n"
    "    if r[1] then return unpack(r, 2, r.n) end\n"
    "    close(co)\n"
    "    error(r[2], 0)\n"
    "  end\n"
    "end\n";

static void log_args(lua_State *L, int level, int first)
{
    HOST_BEGIN(L);
    int n = lua_gettop(L); /* before the buffer, which takes a stack slot */
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    for (int i = first; i <= n; i++) {
        size_t l;
        const char *s = luaL_tolstring(L, i, &l);
        if (i > first) {
            luaL_addchar(&b, '\t');
        }
        luaL_addlstring(&b, s, l > 256 ? 256 : l);
        lua_pop(L, 1);
    }
    luaL_pushresult(&b);
    size_t len;
    const char *msg = lua_tolstring(L, -1, &len);
    const giii_wasm_host_t *h = apph(a);
    if (h->log != NULL) {
        h->log(h->ctx, a->id, level, msg, len > 256 ? 256 : len);
    }
    lua_pop(L, 1);
    HOST_END();
}

static int l_print(lua_State *L)
{
    log_args(L, 1, 1);
    return 0;
}

static int l_log(lua_State *L)
{
    lua_Integer level = luaL_checkinteger(L, 1);
    log_args(L, (int)(level < 0 ? 0 : level > 3 ? 3 : level), 2);
    return 0;
}

/* --- giii.* -------------------------------------------------------------------------------- */

static int usb_result(lua_State *L, giii_err_t err);

/* --- giii.bus (#26): the connectors, through the Bus Broker ------------------------------ */

static giii_bus_t *bus_of(app_t *a, giii_err_t *err)
{
    const giii_lua_host_t *lh = a->rt->host;
    giii_bus_t *b = lh->bus != NULL ? lh->bus(lh->ctx) : NULL;
    giii_app_instance_t *inst = a->rt->sup != NULL ? giii_sup_app(a->rt->sup, a->id) : NULL;
    *err = b == NULL                                                         ? GIII_ERR_UNSUPPORTED
           : inst == NULL || !(inst->perms_granted & GIII_PERM_EXTERNAL_BUS) ? GIII_ERR_DENIED
                                                                             : GIII_OK;
    return *err == GIII_OK ? b : NULL;
}

static giii_bus_handle_t bus_handle(lua_State *L, int i)
{
    lua_Integer v = luaL_checkinteger(L, i);
    return (giii_bus_handle_t){(uint16_t)(v & 0xFFFF), (uint16_t)((v >> 16) & 0xFFFF)};
}

/* giii.bus.ports() -> {{id, name, i2c, gpio, uart, pins = {..}, five_volt}, ...} */
static int l_bus_ports(lua_State *L)
{
    HOST_BEGIN(L);
    const giii_lua_host_t *lh = a->rt->host;
    giii_bus_t *b = lh->bus != NULL ? lh->bus(lh->ctx) : NULL;
    HOST_END();
    lua_newtable(L);
    for (uint8_t i = 0; b != NULL && i < b->nports; i++) {
        const giii_bus_port_t *p = &b->ports[i];
        lua_createtable(L, 0, 7);
        lua_pushstring(L, p->id);
        lua_setfield(L, -2, "id");
        lua_pushstring(L, p->name);
        lua_setfield(L, -2, "name");
        lua_pushboolean(L, (p->fns & (1u << GIII_BUSFN_I2C)) != 0);
        lua_setfield(L, -2, "i2c");
        lua_pushboolean(L, (p->fns & (1u << GIII_BUSFN_GPIO)) != 0);
        lua_setfield(L, -2, "gpio");
        lua_pushboolean(L, (p->fns & (1u << GIII_BUSFN_UART)) != 0);
        lua_setfield(L, -2, "uart");
        lua_pushboolean(L, p->five_volt);
        lua_setfield(L, -2, "five_volt");
        lua_createtable(L, GIII_BUS_PINS, 0);
        for (int k = 0; k < GIII_BUS_PINS; k++) {
            lua_pushstring(L, (p->reserved & (1u << k)) ? "reserved" : p->pin_names[k]);
            lua_rawseti(L, -2, k + 1);
        }
        lua_setfield(L, -2, "pins");
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

static uint32_t opt_u32(lua_State *L, int t, const char *k, uint32_t def)
{
    lua_getfield(L, t, k);
    lua_Integer v = luaL_optinteger(L, -1, (lua_Integer)def);
    lua_pop(L, 1);
    luaL_argcheck(L, v >= 0 && v <= 4000000, t, k);
    return (uint32_t)v;
}

/* giii.bus.open(port, {i2c = {0x23}, clock = 100000, timeout = 20, power = 10})
 *                   | {gpio = {"in_pullup", "out"}} | {uart = 9600} -> handle */
static int l_bus_open(lua_State *L)
{
    const char *port = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    giii_bus_req_t q = {.port = port};
    q.hz = opt_u32(L, 2, "clock", 0);
    q.timeout_ms = opt_u32(L, 2, "timeout", 0);
    q.power_ma = (uint16_t)opt_u32(L, 2, "power", 0);
    if (lua_getfield(L, 2, "i2c") == LUA_TTABLE) {
        q.fn = GIII_BUSFN_I2C;
        lua_Integer n = luaL_len(L, -1);
        luaL_argcheck(L, n >= 1 && n <= GIII_BUS_ADDRS, 2, "i2c = {1..8 addresses}");
        for (lua_Integer i = 1; i <= n; i++) {
            lua_geti(L, -1, i);
            lua_Integer v = luaL_checkinteger(L, -1);
            lua_pop(L, 1);
            luaL_argcheck(L, v >= 0 && v <= 0x7F, 2, "an I2C address");
            q.addrs[q.naddr++] = (uint8_t)v;
        }
    }
    lua_pop(L, 1);
    if (lua_getfield(L, 2, "gpio") == LUA_TTABLE) {
        static const char *const modes[] = {"in", "in_pullup", "in_pulldown", "out", NULL};
        q.fn = GIII_BUSFN_GPIO;
        for (int k = 0; k < GIII_BUS_PINS; k++) {
            if (lua_geti(L, -1, k + 1) != LUA_TNIL) {
                q.pins |= (uint8_t)(1u << k);
                q.modes[k] = (uint8_t)luaL_checkoption(L, -1, NULL, modes);
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    if (lua_getfield(L, 2, "uart") != LUA_TNIL) {
        q.fn = GIII_BUSFN_UART;
        q.baud = (uint32_t)luaL_checkinteger(L, -1);
    }
    lua_pop(L, 1);
    luaL_argcheck(L, q.fn != 0, 2, "i2c, gpio or uart");
    HOST_BEGIN(L);
    giii_err_t err;
    giii_bus_t *b = bus_of(a, &err);
    giii_bus_handle_t h = {0, 0};
    char why[160] = "";
    if (b != NULL) {
        err = giii_bus_open(b, a->id, &q, &h, why, sizeof(why));
    }
    HOST_END();
    if (err != GIII_OK) {
        lua_pushnil(L);
        lua_pushstring(L, giii_err_name(err));
        lua_pushstring(L, why);
        return 3;
    }
    lua_pushinteger(L, (lua_Integer)h.idx | (lua_Integer)h.gen << 16);
    return 1;
}

static int l_bus_close(lua_State *L)
{
    giii_bus_handle_t h = bus_handle(L, 1);
    HOST_BEGIN(L);
    giii_err_t err;
    giii_bus_t *b = bus_of(a, &err);
    if (b != NULL) {
        err = giii_bus_close(b, a->id, h);
    }
    HOST_END();
    return usb_result(L, err);
}

/* giii.bus.i2c(h, addr, write_bytes, read_len) -> read bytes ("" when read_len is 0) */
static int l_bus_i2c(lua_State *L)
{
    giii_bus_handle_t h = bus_handle(L, 1);
    lua_Integer addr = luaL_checkinteger(L, 2);
    size_t wn = 0;
    const char *w = luaL_optlstring(L, 3, "", &wn);
    lua_Integer rn = luaL_optinteger(L, 4, 0);
    luaL_argcheck(L, addr >= 0 && addr <= 0x7F, 2, "an I2C address");
    luaL_argcheck(L, rn >= 0 && rn <= GIII_BUS_XFER_MAX, 4, "0..64 bytes");
    uint8_t r[GIII_BUS_XFER_MAX];
    HOST_BEGIN(L);
    giii_err_t err;
    giii_bus_t *b = bus_of(a, &err);
    if (b != NULL) {
        err = giii_bus_i2c(b, a->id, h, (uint8_t)addr, (const uint8_t *)w, wn, rn > 0 ? r : NULL,
                           (size_t)rn);
    }
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_pushlstring(L, (const char *)r, (size_t)rn);
    return 1;
}

static int l_bus_read(lua_State *L)
{
    giii_bus_handle_t h = bus_handle(L, 1);
    lua_Integer pin = luaL_checkinteger(L, 2);
    HOST_BEGIN(L);
    giii_err_t err;
    giii_bus_t *b = bus_of(a, &err);
    bool lv = false;
    if (b != NULL) {
        err = giii_bus_gpio_read(b, a->id, h, (uint8_t)(pin & 0xFF), &lv);
    }
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_pushboolean(L, lv);
    return 1;
}

static int l_bus_write(lua_State *L)
{
    giii_bus_handle_t h = bus_handle(L, 1);
    lua_Integer pin = luaL_checkinteger(L, 2);
    bool lv = lua_toboolean(L, 3);
    HOST_BEGIN(L);
    giii_err_t err;
    giii_bus_t *b = bus_of(a, &err);
    if (b != NULL) {
        err = giii_bus_gpio_write(b, a->id, h, (uint8_t)(pin & 0xFF), lv);
    }
    HOST_END();
    return usb_result(L, err);
}

static int l_bus_send(lua_State *L)
{
    giii_bus_handle_t h = bus_handle(L, 1);
    size_t n = 0;
    const char *d = luaL_checklstring(L, 2, &n);
    HOST_BEGIN(L);
    giii_err_t err;
    giii_bus_t *b = bus_of(a, &err);
    if (b != NULL) {
        err = giii_bus_uart_write(b, a->id, h, (const uint8_t *)d, n);
    }
    HOST_END();
    return usb_result(L, err);
}

static int l_bus_recv(lua_State *L)
{
    giii_bus_handle_t h = bus_handle(L, 1);
    lua_Integer cap = luaL_optinteger(L, 2, 256);
    luaL_argcheck(L, cap >= 1 && cap <= 256, 2, "1..256 bytes");
    uint8_t d[256];
    HOST_BEGIN(L);
    giii_err_t err;
    giii_bus_t *b = bus_of(a, &err);
    size_t n = b != NULL ? giii_bus_uart_read(b, a->id, h, d, (size_t)cap) : 0;
    HOST_END();
    if (b == NULL) {
        return fail(L, err);
    }
    lua_pushlstring(L, (const char *)d, n);
    return 1;
}

/* --- giii.devices (#26): what is connected, and features providers add ------------------- */

static giii_devreg_t *devs_of(app_t *a)
{
    const giii_lua_host_t *lh = a->rt->host;
    return lh->devices != NULL ? lh->devices(lh->ctx) : NULL;
}

static void push_device(lua_State *L, const app_t *a, const giii_devreg_entry_t *e)
{
    static const char *const src[] = {"builtin", "port", "usb", "ble"};
    lua_createtable(L, 0, 6);
    lua_pushstring(L, e->name);
    lua_setfield(L, -2, "name");
    lua_pushstring(L, e->feature);
    lua_setfield(L, -2, "feature");
    lua_pushstring(L, e->unit);
    lua_setfield(L, -2, "unit");
    lua_pushstring(L, e->source < 4 ? src[e->source] : "?");
    lua_setfield(L, -2, "source");
    if (e->nvalue > 0) {
        lua_createtable(L, e->nvalue, 0);
        for (uint8_t i = 0; i < e->nvalue; i++) {
            lua_pushnumber(L, (lua_Number)e->value[i]);
            lua_rawseti(L, -2, i + 1);
        }
        lua_setfield(L, -2, "value");
        lua_pushinteger(L, (lua_Integer)((now_us((app_t *)a) - e->t_us) / 1000));
        lua_setfield(L, -2, "age_ms");
    }
}

/* giii.devices.list() -> every device; giii.devices.find(feature) -> one or nil */
static int l_dev_list(lua_State *L)
{
    HOST_BEGIN(L);
    giii_devreg_t *r = devs_of(a);
    HOST_END();
    lua_newtable(L);
    int k = 1;
    for (int i = 0; r != NULL && i < GIII_DEVREG_MAX; i++) {
        if (r->e[i].used) {
            push_device(L, a, &r->e[i]);
            lua_rawseti(L, -2, k++);
        }
    }
    return 1;
}

static int l_dev_find(lua_State *L)
{
    const char *f = luaL_checkstring(L, 1);
    HOST_BEGIN(L);
    giii_devreg_t *r = devs_of(a);
    const giii_devreg_entry_t *e = r != NULL ? giii_devreg_find(r, f) : NULL;
    HOST_END();
    if (e == NULL) {
        lua_pushnil(L);
        return 1; /* absent: an optional feature shows its other UI */
    }
    push_device(L, a, e);
    return 1;
}

/* giii.devices.provide(feature, name, unit): a driver adds what it reads */
static int l_dev_provide(lua_State *L)
{
    const char *f = luaL_checkstring(L, 1);
    const char *name = luaL_optstring(L, 2, f);
    const char *unit = luaL_optstring(L, 3, "");
    HOST_BEGIN(L);
    giii_err_t err;
    giii_devreg_t *r = bus_of(a, &err) != NULL ? devs_of(a) : NULL;
    if (r != NULL) {
        /* the OS's own inputs and devices are not for apps to pretend to be */
        if (strncmp(f, "input.", 6) == 0 || giii_devreg_has(r, f)) {
            err = GIII_ERR_DENIED;
        } else {
            err = giii_devreg_add(r, GIII_DEVSRC_PORT, name, f, unit, a->id) >= 0
                      ? GIII_OK
                      : GIII_ERR_INVALID_ARG;
        }
    } else if (err == GIII_OK) {
        err = GIII_ERR_UNSUPPORTED;
    }
    HOST_END();
    return usb_result(L, err);
}

static int l_dev_publish(lua_State *L)
{
    const char *f = luaL_checkstring(L, 1);
    int n = lua_gettop(L) - 1;
    luaL_argcheck(L, n >= 1 && n <= 3, 2, "1..3 values");
    float v[3];
    for (int i = 0; i < n; i++) {
        v[i] = (float)luaL_checknumber(L, i + 2);
    }
    HOST_BEGIN(L);
    giii_devreg_t *r = devs_of(a);
    giii_err_t err = r != NULL ? giii_devreg_publish(r, a->id, f, v, (uint8_t)n, now_us(a))
                               : GIII_ERR_UNSUPPORTED;
    HOST_END();
    return usb_result(L, err);
}

/* --- giii.usb (#21): the device as a PC's controller or MIDI instrument ----------------- */

static int l_usb_mode(lua_State *L)
{
    HOST_BEGIN(L);
    const giii_lua_host_t *lh = a->rt->host;
    const char *m = lh->usb_mode != NULL ? lh->usb_mode(lh->ctx) : "charge";
    HOST_END();
    lua_pushstring(L, m);
    return 1;
}

static int usb_result(lua_State *L, giii_err_t err)
{
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_usb_open(lua_State *L)
{
    static const char *const kinds[] = {"hid", "midi", NULL};
    int k = luaL_checkoption(L, 1, NULL, kinds);
    HOST_BEGIN(L);
    const giii_lua_host_t *lh = a->rt->host;
    giii_err_t err = lh->usb_lease != NULL ? lh->usb_lease(lh->ctx, a->id, (uint8_t)(k + 1), true)
                                           : GIII_ERR_UNSUPPORTED;
    HOST_END();
    return usb_result(L, err);
}

static int l_usb_close(lua_State *L)
{
    HOST_BEGIN(L);
    const giii_lua_host_t *lh = a->rt->host;
    if (lh->usb_lease != NULL) {
        (void)lh->usb_lease(lh->ctx, a->id, 0, false);
    }
    HOST_END();
    return 0;
}

static int usb_send(lua_State *L, uint8_t what, const uint8_t *data, size_t len)
{
    HOST_BEGIN(L);
    const giii_lua_host_t *lh = a->rt->host;
    giii_err_t err =
        lh->usb_send != NULL ? lh->usb_send(lh->ctx, a->id, what, data, len) : GIII_ERR_UNSUPPORTED;
    HOST_END();
    return usb_result(L, err);
}

static int8_t field8(lua_State *L, const char *k, int lo, int hi, int def)
{
    lua_getfield(L, 1, k);
    lua_Integer v = luaL_optinteger(L, -1, def);
    lua_pop(L, 1);
    luaL_argcheck(L, v >= lo && v <= hi, 1, k);
    return (int8_t)v;
}

/* giii.usb.pad{buttons = bits, hat = -1..7, x, y, z, rz = -127..127} */
static int l_usb_pad(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_getfield(L, 1, "buttons");
    lua_Integer b = luaL_optinteger(L, -1, 0);
    lua_pop(L, 1);
    luaL_argcheck(L, b >= 0 && b <= 0xFFFF, 1, "buttons are 16 bits");
    uint8_t d[7] = {(uint8_t)(b & 0xFF),
                    (uint8_t)(b >> 8),
                    (uint8_t)field8(L, "hat", -1, 7, -1),
                    (uint8_t)field8(L, "x", -127, 127, 0),
                    (uint8_t)field8(L, "y", -127, 127, 0),
                    (uint8_t)field8(L, "z", -127, 127, 0),
                    (uint8_t)field8(L, "rz", -127, 127, 0)};
    return usb_send(L, 1, d, sizeof(d));
}

/* giii.usb.keys(modifiers, {usage, ...}) : up to 6 keys held (HID usages, 0x04 = a) */
static int l_usb_keys(lua_State *L)
{
    lua_Integer mods = luaL_checkinteger(L, 1);
    luaL_argcheck(L, mods >= 0 && mods <= 0xFF, 1, "modifier bits");
    uint8_t d[7] = {(uint8_t)mods, 0, 0, 0, 0, 0, 0};
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        lua_Integer n = luaL_len(L, 2);
        luaL_argcheck(L, n <= 6, 2, "up to 6 keys");
        for (lua_Integer i = 1; i <= n; i++) {
            lua_geti(L, 2, i);
            lua_Integer k = luaL_checkinteger(L, -1);
            lua_pop(L, 1);
            luaL_argcheck(L, k >= 0 && k <= 0x65, 2, "key usage 0..0x65");
            d[i] = (uint8_t)k;
        }
    }
    return usb_send(L, 2, d, sizeof(d));
}

/* giii.usb.midi(status, d1, d2): one message (note on 0x90 | channel, ...) */
static int l_usb_midi(lua_State *L)
{
    uint8_t d[3];
    int n = lua_gettop(L);
    luaL_argcheck(L, n >= 1 && n <= 3, 1, "status [, data1 [, data2]]");
    for (int i = 0; i < n; i++) {
        lua_Integer v = luaL_checkinteger(L, i + 1);
        luaL_argcheck(L, v >= 0 && v <= 0xFF, i + 1, "a byte");
        d[i] = (uint8_t)v;
    }
    return usb_send(L, 3, d, (size_t)n);
}

/* giii.share(action, type, data): another app gets it, chosen by the owner (#25) */
static int l_share(lua_State *L)
{
    HOST_BEGIN(L);
    size_t an, tn, dn;
    const char *action = luaL_checklstring(L, 1, &an);
    const char *type = luaL_checklstring(L, 2, &tn);
    const char *data = luaL_optlstring(L, 3, "", &dn);
    luaL_argcheck(L, an > 0 && an < 32, 1, "action of 1..31 bytes");
    luaL_argcheck(L, tn > 0 && tn < 32, 2, "type of 1..31 bytes");
    luaL_argcheck(L, dn <= 256, 3, "up to 256 bytes");
    const giii_lua_host_t *lh = a->rt->host;
    giii_err_t err = lh->share != NULL ? lh->share(lh->ctx, a->id, action, type, data, dn)
                                       : GIII_ERR_UNSUPPORTED;
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_abi(lua_State *L)
{
    lua_pushinteger(L, GIII_LUA_ABI);
    return 1;
}

static int l_feature(lua_State *L)
{
    HOST_BEGIN(L);
    size_t n;
    const char *name = luaL_checklstring(L, 1, &n);
    giii_feature_status_t r = GIII_FEATURE_UNSUPPORTED;
    const giii_wasm_host_t *h = apph(a);
    if (n < 32 && h->feature != NULL) {
        r = h->feature(h->ctx, a->id, name);
    }
    HOST_END();
    lua_pushinteger(L, r);
    return 1;
}

static int l_exit(lua_State *L)
{
    app_t *a = A(L);
    a->exiting = true;
    a->exit_code = (int32_t)luaL_optinteger(L, 1, 0);
    a->over = true;
    lua_sethook(L, hook, LUA_MASKCOUNT, 1);
    return luaL_error(L, "giii exit");
}

static int l_time_us(lua_State *L)
{
    lua_pushinteger(L, now_us(A(L)));
    return 1;
}

static int l_time_ms(lua_State *L)
{
    lua_pushinteger(L, now_us(A(L)) / 1000);
    return 1;
}

static int l_on(lua_State *L)
{
    static const char *const names[] = {
        "input",  "tick",       "foreground", "background", "suspend", "resume", "stop",   "camera",
        "sensor", "low_memory", "storage",    "time",       "power",   "event",  "intent", NULL};
    (void)luaL_checkoption(L, 1, NULL, names);
    if (!lua_isnil(L, 2)) {
        luaL_checktype(L, 2, LUA_TFUNCTION);
    }
    lua_settop(L, 2);
    (void)lua_getfield(L, LUA_REGISTRYINDEX, K_HANDLERS);
    lua_insert(L, 1);
    lua_settable(L, 1);
    return 0;
}

/* timers -------------------------------------------------------------------------------------- */

static int add_timer(lua_State *L, bool repeat)
{
    app_t *a = A(L);
    lua_Integer ms = luaL_checkinteger(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    luaL_argcheck(L, ms >= (repeat ? 10 : 0) && ms <= 86400000, 1,
                  repeat ? "10 .. 86400000 ms" : "0 .. 86400000 ms");
    int slot = -1;
    for (int i = 0; i < GIII_LUA_MAX_TIMERS && slot < 0; i++) {
        if (!a->timers[i].used) {
            slot = i;
        }
    }
    if (slot < 0) {
        return fail(L, GIII_ERR_NO_SPACE);
    }
    uint32_t id = ++a->next_timer;
    if (id == 0) {
        id = ++a->next_timer;
    }
    (void)lua_getfield(L, LUA_REGISTRYINDEX, K_TIMERS);
    lua_pushvalue(L, 2);
    lua_rawseti(L, -2, id);
    a->timers[slot] = (timer_t_){.used = true,
                                 .id = id,
                                 .due_us = now_us(a) + ms * 1000,
                                 .every_ms = repeat ? (uint32_t)ms : 0};
    lua_pushinteger(L, id);
    return 1;
}

static int l_after(lua_State *L)
{
    return add_timer(L, false);
}

static int l_every(lua_State *L)
{
    return add_timer(L, true);
}

static void drop_timer(app_t *a, lua_State *L, int slot)
{
    (void)lua_getfield(L, LUA_REGISTRYINDEX, K_TIMERS);
    lua_pushnil(L);
    lua_rawseti(L, -2, a->timers[slot].id);
    lua_pop(L, 1);
    a->timers[slot].used = false;
}

static int l_cancel(lua_State *L)
{
    app_t *a = A(L);
    lua_Integer id = luaL_checkinteger(L, 1);
    for (int i = 0; i < GIII_LUA_MAX_TIMERS; i++) {
        if (a->timers[i].used && a->timers[i].id == (uint32_t)id) {
            drop_timer(a, L, i);
            lua_pushboolean(L, 1);
            return 1;
        }
    }
    lua_pushboolean(L, 0);
    return 1;
}

/* handles ------------------------------------------------------------------------------------- */

static void free_object(app_t *a, uint8_t type, void *obj)
{
    const giii_wasm_host_t *h = apph(a);
    const giii_lua_host_t *lh = a->rt->host;
    if (type == H_SPRITE) {
        sprite_t *sp = obj;
        app_free(a, sp, sizeof(*sp) + sp->bytes);
    } else if (type == H_PCM) {
        pcm_t *p = obj;
        if (h->pcm_close != NULL) {
            h->pcm_close(h->ctx, p->stream);
        }
        app_free(a, p, sizeof(*p));
    } else if (type == H_CAM) {
        if (h->cam_close != NULL) {
            h->cam_close(h->ctx, a->id);
        }
        a->cam_open = false;
    } else if (type == H_SENSOR) {
        sensor_t *s = obj;
        if (lh->sensor_close != NULL) {
            lh->sensor_close(lh->ctx, a->id, s->sub);
        }
        app_free(a, s, sizeof(*s));
    } else if (type == H_MIC) {
        mic_t *m = obj;
        if (lh->mic_close != NULL) {
            lh->mic_close(lh->ctx, m->stream);
        }
        app_free(a, m, sizeof(*m));
    }
}

static int push_handle(lua_State *L, app_t *a, uint8_t type, void *obj)
{
    giii_handle_t hd = 0;
    giii_err_t err = giii_htable_alloc(&a->handles, type, a->id, obj, &hd);
    if (err != GIII_OK) {
        free_object(a, type, obj);
        return fail(L, err);
    }
    lua_pushinteger(L, (lua_Integer)hd);
    return 1;
}

static giii_err_t get_handle(lua_State *L, int i, uint8_t type, void **obj)
{
    app_t *a = A(L);
    lua_Integer h = luaL_checkinteger(L, i);
    if (h <= 0 || h > (lua_Integer)UINT32_MAX) {
        return GIII_ERR_INVALID_ARG;
    }
    return giii_htable_get(&a->handles, (giii_handle_t)h, type, a->id, obj);
}

static int close_handle(lua_State *L, uint8_t type)
{
    app_t *a = A(L);
    void *obj = NULL;
    giii_err_t err = get_handle(L, 1, type, &obj);
    if (err != GIII_OK) {
        return fail(L, err);
    }
    (void)giii_htable_free(&a->handles, (giii_handle_t)lua_tointeger(L, 1), a->id);
    free_object(a, type, obj);
    lua_pushboolean(L, 1);
    return 1;
}

static void release_all(app_t *a)
{
    for (uint16_t i = 0; i < HANDLES; i++) {
        if (a->slots[i].used) {
            free_object(a, a->slots[i].type, a->slots[i].object);
            a->slots[i].used = false;
        }
    }
    (void)giii_htable_init(&a->handles, a->slots, HANDLES);
}

/* graphics ------------------------------------------------------------------------------------ */

static giii_canvas_t *surface(app_t *a)
{
    const giii_wasm_host_t *h = apph(a);
    return h->surface != NULL ? h->surface(h->ctx, a->id) : NULL;
}

static giii_err_t flush(app_t *a, uint32_t *executed)
{
    giii_canvas_t *dst = surface(a);
    giii_err_t err = GIII_OK;
    if (dst == NULL) {
        err = GIII_ERR_UNSUPPORTED;
    } else if (a->batch_len > 0) {
        giii_canvas_t table[GIII_WASM_MAX_SPRITES];
        for (uint8_t i = 0; i < a->nbatch_sprites && err == GIII_OK; i++) {
            void *obj = NULL;
            err = giii_htable_get(&a->handles, a->batch_sprites[i], H_SPRITE, a->id, &obj);
            if (err == GIII_OK) {
                table[i] = ((sprite_t *)obj)->canvas;
            }
        }
        if (err == GIII_OK) {
            const giii_wasm_host_t *h = apph(a);
            giii_cmd_ctx_t cx = {
                .sprites = table, .sprite_count = a->nbatch_sprites, .font = h->font};
            giii_cmd_result_t res = {0};
            err = giii_cmd_exec(dst, &cx, a->batch, a->batch_len, &res);
            if (h->present != NULL && !giii_rect_empty(res.damage)) {
                h->present(h->ctx, a->id, res.damage);
            }
            if (executed != NULL) {
                *executed = res.executed;
            }
        }
    }
    a->batch_len = 0;
    a->nbatch_sprites = 0;
    return err;
}

/* Room for `n` more bytes in the batch, presenting what is queued when it is full. */
static uint8_t *reserve(lua_State *L, size_t n)
{
    app_t *a = A(L);
    if (a->batch == NULL) {
        a->batch = app_alloc(a, BATCH_MAX);
        if (a->batch == NULL) {
            (void)luaL_error(L, "not enough memory");
            abort(); /* not reached: luaL_error does not return */
        }
    }
    if (a->batch_len + n > BATCH_MAX) {
        (void)flush(a, NULL);
    }
    uint8_t *p = a->batch + a->batch_len;
    a->batch_len += (uint32_t)n;
    return p;
}

static uint8_t *put16(uint8_t *p, int32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)((uint32_t)v >> 8);
    return p + 2;
}

static int l_gfx_size(lua_State *L)
{
    giii_canvas_t *c = surface(A(L));
    if (c == NULL) {
        return fail(L, GIII_ERR_UNSUPPORTED);
    }
    lua_pushinteger(L, c->w);
    lua_pushinteger(L, c->h);
    return 2;
}

static int l_gfx_rgb(lua_State *L)
{
    lua_Integer r = luaL_checkinteger(L, 1), g = luaL_checkinteger(L, 2),
                b = luaL_checkinteger(L, 3);
    luaL_argcheck(L, r >= 0 && r <= 255 && g >= 0 && g <= 255 && b >= 0 && b <= 255, 1, "0 .. 255");
    lua_pushinteger(L, giii_rgb((uint8_t)r, (uint8_t)g, (uint8_t)b));
    return 1;
}

static int l_gfx_clear(lua_State *L)
{
    uint16_t c = color_arg(L, 1);
    uint8_t *p = reserve(L, 3);
    *p++ = 0x01;
    (void)put16(p, c);
    return 0;
}

static int rect_cmd(lua_State *L, uint8_t op)
{
    int16_t x = arg16(L, 1), y = arg16(L, 2), w = arg16(L, 3), h = arg16(L, 4);
    uint16_t c = color_arg(L, 5);
    uint8_t *p = reserve(L, 11);
    *p++ = op;
    p = put16(p, x);
    p = put16(p, y);
    p = put16(p, w);
    p = put16(p, h);
    (void)put16(p, c);
    return 0;
}

static int l_gfx_fill(lua_State *L)
{
    return rect_cmd(L, 0x02);
}

static int l_gfx_rect(lua_State *L)
{
    return rect_cmd(L, 0x03);
}

static int l_gfx_line(lua_State *L)
{
    return rect_cmd(L, 0x04);
}

static int l_gfx_text(lua_State *L)
{
    app_t *a = A(L);
    int16_t x = arg16(L, 1), y = arg16(L, 2);
    size_t len;
    const char *s = luaL_checklstring(L, 3, &len);
    uint16_t c = color_arg(L, 4);
    giii_canvas_t *dst = surface(a);
    const giii_wasm_host_t *h = apph(a);
    int16_t w = opt16(L, 5, (int16_t)(dst != NULL ? dst->w - x : 320));
    int16_t hh = opt16(L, 6, (int16_t)(h->font != NULL ? h->font->height + 2 : 14));
    bool wrap = lua_toboolean(L, 7);
    if (len > 1024) {
        len = 1024; /* one command; longer text goes in several */
    }
    uint8_t *p = reserve(L, 14 + len);
    *p++ = 0x05;
    p = put16(p, x);
    p = put16(p, y);
    p = put16(p, w);
    p = put16(p, hh);
    p = put16(p, c);
    *p++ = wrap ? 1 : 0;
    p = put16(p, (int32_t)len);
    memcpy(p, s, len);
    return 0;
}

static int l_gfx_clip(lua_State *L)
{
    int16_t x = 0, y = 0, w = -1, h = -1;
    if (!lua_isnoneornil(L, 1)) {
        x = arg16(L, 1);
        y = arg16(L, 2);
        w = arg16(L, 3);
        h = arg16(L, 4);
    }
    uint8_t *p = reserve(L, 9);
    *p++ = 0x07;
    p = put16(p, x);
    p = put16(p, y);
    p = put16(p, w);
    (void)put16(p, h);
    return 0;
}

static int l_gfx_blit(lua_State *L)
{
    app_t *a = A(L);
    void *obj = NULL;
    giii_err_t err = get_handle(L, 1, H_SPRITE, &obj);
    if (err != GIII_OK) {
        return fail(L, err);
    }
    sprite_t *sp = obj;
    int16_t dx = arg16(L, 2), dy = arg16(L, 3);
    int16_t sx = opt16(L, 4, 0), sy = opt16(L, 5, 0);
    int16_t sw = opt16(L, 6, sp->canvas.w), sh = opt16(L, 7, sp->canvas.h);
    lua_Integer key = luaL_optinteger(L, 8, -1);
    luaL_argcheck(L, key >= -1 && key <= 0xFFFF, 8, "RGB565 key or -1");
    giii_handle_t hd = (giii_handle_t)lua_tointeger(L, 1);
    if (a->batch != NULL && a->batch_len + 18 > BATCH_MAX) {
        (void)flush(a, NULL); /* make room first: the sprite table restarts with the batch */
    }
    int idx = -1;
    for (uint8_t i = 0; i < a->nbatch_sprites; i++) {
        if (a->batch_sprites[i] == hd) {
            idx = i;
        }
    }
    if (idx < 0) {
        if (a->nbatch_sprites == GIII_WASM_MAX_SPRITES) {
            (void)flush(a, NULL);
        }
        idx = a->nbatch_sprites;
        a->batch_sprites[a->nbatch_sprites++] = hd;
    }
    uint8_t *p = reserve(L, 18);
    *p++ = 0x06;
    *p++ = (uint8_t)idx;
    p = put16(p, dx);
    p = put16(p, dy);
    p = put16(p, sx);
    p = put16(p, sy);
    p = put16(p, sw);
    p = put16(p, sh);
    int32_t k = (int32_t)key;
    for (int i = 0; i < 4; i++) {
        *p++ = (uint8_t)((uint32_t)k >> (8 * i));
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_gfx_present(lua_State *L)
{
    HOST_BEGIN(L);
    uint32_t executed = 0;
    giii_err_t err = flush(a, &executed);
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_pushinteger(L, executed);
    return 1;
}

static int l_sprite(lua_State *L)
{
    app_t *a = A(L);
    lua_Integer w = luaL_checkinteger(L, 1), h = luaL_checkinteger(L, 2);
    size_t len;
    const char *px = luaL_checklstring(L, 3, &len);
    if (w <= 0 || h <= 0 || w > INT16_MAX || h > INT16_MAX || w * h > MAX_SPRITE_PIXELS ||
        len != (size_t)w * (size_t)h * 2) {
        return fail(L, GIII_ERR_INVALID_ARG);
    }
    sprite_t *sp = app_alloc(a, sizeof(*sp) + len);
    if (sp == NULL) {
        return fail(L, GIII_ERR_NO_MEM);
    }
    sp->px = (uint16_t *)(sp + 1);
    sp->bytes = (uint32_t)len;
    memcpy(sp->px, px, len);
    giii_canvas_init(&sp->canvas, sp->px, (int16_t)w, (int16_t)h, (int16_t)w);
    return push_handle(L, a, H_SPRITE, sp);
}

/* New pixels for an existing sprite (camera preview, animation) without a new allocation. */
static int l_sprite_set(lua_State *L)
{
    void *obj = NULL;
    giii_err_t err = get_handle(L, 1, H_SPRITE, &obj);
    size_t len;
    const char *px = luaL_checklstring(L, 2, &len);
    if (err == GIII_OK && len != ((sprite_t *)obj)->bytes) {
        err = GIII_ERR_INVALID_ARG;
    }
    if (err != GIII_OK) {
        return fail(L, err);
    }
    memcpy(((sprite_t *)obj)->px, px, len);
    lua_pushboolean(L, 1);
    return 1;
}

static int l_sprite_free(lua_State *L)
{
    return close_handle(L, H_SPRITE);
}

/* audio ------------------------------------------------------------------------------------------
 */

static int l_pcm_open(lua_State *L)
{
    HOST_BEGIN(L);
    lua_Integer rate = luaL_checkinteger(L, 1), ch = luaL_optinteger(L, 2, 1);
    const giii_wasm_host_t *h = apph(a);
    giii_err_t err = GIII_OK;
    pcm_t *p = NULL;
    if (h->pcm_open == NULL) {
        err = GIII_ERR_UNSUPPORTED;
    } else if (rate < 8000 || rate > 48000 || (ch != 1 && ch != 2) ||
               giii_htable_count_owner(&a->handles, a->id, H_PCM) > 0) {
        err = GIII_ERR_INVALID_ARG;
    } else {
        p = app_alloc(a, sizeof(*p));
        err = p == NULL ? GIII_ERR_NO_MEM
                        : h->pcm_open(h->ctx, a->id, (uint32_t)rate, (uint8_t)ch, &p->stream);
        if (err != GIII_OK) {
            app_free(a, p, sizeof(*p));
        }
    }
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    p->rate = (uint32_t)rate;
    p->channels = (uint8_t)ch;
    return push_handle(L, a, H_PCM, p);
}

static giii_err_t pcm_push(app_t *a, pcm_t *p, const int16_t *pcm, uint32_t frames,
                           uint32_t *accepted)
{
    const giii_wasm_host_t *h = apph(a);
    uint32_t got = 0;
    if (h->pcm_write == NULL) {
        return GIII_ERR_UNSUPPORTED;
    }
    giii_err_t err = h->pcm_write(h->ctx, p->stream, pcm, frames, &got);
    *accepted += got;
    return err;
}

static int l_pcm_write(lua_State *L)
{
    HOST_BEGIN(L);
    void *obj = NULL;
    giii_err_t err = get_handle(L, 1, H_PCM, &obj);
    size_t len;
    const char *s = luaL_checklstring(L, 2, &len);
    uint32_t accepted = 0;
    if (err == GIII_OK) {
        pcm_t *p = obj;
        size_t frame_bytes = (size_t)2 * p->channels;
        size_t frames = len / frame_bytes;
        if (frames > MAX_PCM_FRAMES) {
            frames = MAX_PCM_FRAMES;
        }
        int16_t chunk[CHUNK_FRAMES * 2]; /* a Lua string is not 16-bit aligned */
        for (size_t done = 0; done < frames && err == GIII_OK;) {
            size_t n = frames - done > CHUNK_FRAMES ? CHUNK_FRAMES : frames - done;
            memcpy(chunk, s + done * frame_bytes, n * frame_bytes);
            uint32_t before = accepted;
            err = pcm_push(a, p, chunk, (uint32_t)n, &accepted);
            done += n;
            if (accepted - before < n) {
                break; /* the ring is full: the app sends the rest later */
            }
        }
    }
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_pushinteger(L, accepted);
    return 1;
}

/* A tone generated here, so a note costs one call and no per-sample Lua. */
static int l_pcm_tone(lua_State *L)
{
    HOST_BEGIN(L);
    void *obj = NULL;
    giii_err_t err = get_handle(L, 1, H_PCM, &obj);
    lua_Number hz = luaL_checknumber(L, 2);
    lua_Integer ms = luaL_checkinteger(L, 3);
    lua_Number vol = luaL_optnumber(L, 4, 0.5);
    uint32_t accepted = 0;
    if (err == GIII_OK && (hz < 20 || hz > 20000 || ms < 1 || ms > 2000 || vol < 0 || vol > 1)) {
        err = GIII_ERR_INVALID_ARG;
    }
    if (err == GIII_OK) {
        pcm_t *p = obj;
        uint32_t frames = (uint32_t)((uint64_t)p->rate * (uint64_t)ms / 1000u);
        if (frames > MAX_PCM_FRAMES) {
            frames = MAX_PCM_FRAMES;
        }
        int16_t chunk[CHUNK_FRAMES * 2];
        float step = (float)(2.0 * 3.14159265358979 * hz / (double)p->rate);
        float amp = (float)(vol * 32000.0);
        for (uint32_t done = 0; done < frames && err == GIII_OK;) {
            uint32_t n = frames - done > CHUNK_FRAMES ? CHUNK_FRAMES : frames - done;
            for (uint32_t i = 0; i < n; i++) {
                int16_t v = (int16_t)(sinf(p->phase) * amp);
                p->phase += step;
                if (p->phase > 6.2831853f) {
                    p->phase -= 6.2831853f;
                }
                chunk[(size_t)i * p->channels] = v;
                if (p->channels == 2) {
                    chunk[i * 2 + 1] = v;
                }
            }
            uint32_t before = accepted;
            err = pcm_push(a, p, chunk, n, &accepted);
            done += n;
            if (accepted - before < n) {
                break;
            }
        }
    }
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_pushinteger(L, accepted);
    return 1;
}

static int l_pcm_close(lua_State *L)
{
    return close_handle(L, H_PCM);
}

static int l_mic_open(lua_State *L)
{
    HOST_BEGIN(L);
    lua_Integer rate = luaL_checkinteger(L, 1), mode = luaL_optinteger(L, 2, 4 /* mono */);
    const giii_lua_host_t *lh = a->rt->host;
    giii_err_t err = GIII_OK;
    mic_t *m = NULL;
    if (lh->mic_open == NULL || lh->mic_read == NULL) {
        err = GIII_ERR_UNSUPPORTED;
    } else if (rate < 8000 || rate > 48000 || mode < 1 || mode > 4 ||
               giii_htable_count_owner(&a->handles, a->id, H_MIC) > 0) {
        err = GIII_ERR_INVALID_ARG;
    } else {
        m = app_alloc(a, sizeof(*m));
        err = m == NULL ? GIII_ERR_NO_MEM
                        : lh->mic_open(lh->ctx, a->id, (uint32_t)rate, (uint8_t)mode, &m->stream);
        if (err != GIII_OK) {
            app_free(a, m, sizeof(*m));
        }
    }
    HOST_END();
    return err != GIII_OK ? fail(L, err) : push_handle(L, a, H_MIC, m);
}

static int l_mic_read(lua_State *L)
{
    HOST_BEGIN(L);
    void *obj = NULL;
    giii_err_t err = get_handle(L, 1, H_MIC, &obj);
    lua_Integer max = luaL_optinteger(L, 2, MAX_MIC_SAMPLES);
    luaL_argcheck(L, max > 0 && max <= MAX_MIC_SAMPLES, 2, "1 .. 4096 samples");
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    const giii_lua_host_t *lh = a->rt->host;
    for (lua_Integer done = 0; err == GIII_OK && done < max;) {
        int16_t chunk[CHUNK_FRAMES];
        uint32_t n = (uint32_t)(max - done > CHUNK_FRAMES ? CHUNK_FRAMES : max - done);
        uint32_t got = 0;
        err = lh->mic_read == NULL ? GIII_ERR_UNSUPPORTED
                                   : lh->mic_read(lh->ctx, ((mic_t *)obj)->stream, chunk, n, &got);
        luaL_addlstring(&b, (const char *)chunk, (size_t)got * 2);
        done += got;
        if (got < n) {
            break;
        }
    }
    luaL_pushresult(&b);
    HOST_END();
    return err != GIII_OK ? fail(L, err) : 1;
}

static int l_mic_close(lua_State *L)
{
    return close_handle(L, H_MIC);
}

/* camera -----------------------------------------------------------------------------------------
 */

static int l_cam_open(lua_State *L)
{
    HOST_BEGIN(L);
    lua_Integer w = luaL_checkinteger(L, 1), h = luaL_checkinteger(L, 2),
                fmt = luaL_optinteger(L, 3, GIII_PIX_RGB565), fps = luaL_optinteger(L, 4, 10);
    const giii_wasm_host_t *hh = apph(a);
    giii_err_t err;
    if (hh->cam_open == NULL || hh->cam_copy == NULL || hh->cam_release == NULL) {
        err = GIII_ERR_UNSUPPORTED;
    } else if (a->cam_open) {
        err = GIII_ERR_BUSY;
    } else if (w <= 0 || h <= 0 || w > 640 || h > 480 || fmt <= 0 || fmt > 255 || fps <= 0 ||
               fps > 60) {
        err = GIII_ERR_INVALID_ARG;
    } else {
        giii_cam_mode_t m = {(uint16_t)w, (uint16_t)h, (uint8_t)fmt, (uint8_t)fps};
        err = hh->cam_open(hh->ctx, a->id, &m);
    }
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    a->cam_open = true;
    return push_handle(L, a, H_CAM, a);
}

static int l_cam_copy(lua_State *L)
{
    HOST_BEGIN(L);
    void *obj = NULL;
    giii_err_t err = get_handle(L, 1, H_CAM, &obj);
    lua_Integer frame = luaL_checkinteger(L, 2);
    lua_Integer x = luaL_checkinteger(L, 3), y = luaL_checkinteger(L, 4),
                w = luaL_checkinteger(L, 5), h = luaL_checkinteger(L, 6),
                fmt = luaL_optinteger(L, 7, GIII_PIX_RGB565);
    if (err == GIII_OK &&
        (frame < 0 || frame > 0xFFFF || x < 0 || y < 0 || w <= 0 || h <= 0 || x > 0xFFFF ||
         y > 0xFFFF || w > 640 || h > 480 || fmt <= 0 || fmt > 255)) {
        err = GIII_ERR_INVALID_ARG;
    }
    size_t got = 0;
    if (err == GIII_OK) {
        size_t cap = (size_t)(w * h * 2);
        luaL_Buffer b;
        char *dst = luaL_buffinitsize(L, &b, cap); /* charged like any Lua allocation */
        giii_img_rect_t r = {(uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h};
        const giii_wasm_host_t *hh = apph(a);
        err = hh->cam_copy == NULL ? GIII_ERR_UNSUPPORTED
                                   : hh->cam_copy(hh->ctx, a->id, (uint16_t)frame, &r, (uint8_t)fmt,
                                                  (uint8_t *)dst, cap, &got);
        luaL_pushresultsize(&b, err == GIII_OK ? got : 0);
    }
    HOST_END();
    return err != GIII_OK ? fail(L, err) : 1;
}

static int l_cam_release(lua_State *L)
{
    app_t *a = A(L);
    void *obj = NULL;
    giii_err_t err = get_handle(L, 1, H_CAM, &obj);
    lua_Integer frame = luaL_checkinteger(L, 2);
    if (err == GIII_OK) {
        const giii_wasm_host_t *hh = apph(a);
        err = hh->cam_release == NULL         ? GIII_ERR_UNSUPPORTED
              : frame >= 0 && frame <= 0xFFFF ? hh->cam_release(hh->ctx, a->id, (uint16_t)frame)
                                              : GIII_ERR_INVALID_ARG;
    }
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_cam_close(lua_State *L)
{
    return close_handle(L, H_CAM);
}

/* sensors ----------------------------------------------------------------------------------------
 */

static const char *const k_sensors[] = {"accel",     "gyro",        "mag", "light",
                                        "proximity", "orientation", NULL};

static int l_sensor_open(lua_State *L)
{
    HOST_BEGIN(L);
    int kind = luaL_checkoption(L, 1, NULL, k_sensors) + 1; /* GIII_SENSOR_ACCEL = 1 ... */
    lua_Integer hz = luaL_optinteger(L, 2, 50);
    const giii_lua_host_t *lh = a->rt->host;
    giii_err_t err = GIII_OK;
    sensor_t *s = NULL;
    if (lh->sensor_open == NULL || lh->sensor_read == NULL) {
        err = GIII_ERR_UNSUPPORTED;
    } else if (hz < 1 || hz > 400) {
        err = GIII_ERR_INVALID_ARG;
    } else {
        s = app_alloc(a, sizeof(*s));
        err = s == NULL ? GIII_ERR_NO_MEM
                        : lh->sensor_open(lh->ctx, a->id, (uint8_t)kind, (uint16_t)hz, &s->sub);
        if (err != GIII_OK) {
            app_free(a, s, sizeof(*s));
        }
    }
    HOST_END();
    return err != GIII_OK ? fail(L, err) : push_handle(L, a, H_SENSOR, s);
}

static int l_sensor_read(lua_State *L)
{
    HOST_BEGIN(L);
    void *obj = NULL;
    giii_err_t err = get_handle(L, 1, H_SENSOR, &obj);
    giii_sensor_sample_t smp;
    memset(&smp, 0, sizeof(smp));
    if (err == GIII_OK) {
        const giii_lua_host_t *lh = a->rt->host;
        err = lh->sensor_read == NULL
                  ? GIII_ERR_UNSUPPORTED
                  : lh->sensor_read(lh->ctx, a->id, ((sensor_t *)obj)->sub, &smp);
    }
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_createtable(L, 0, 8);
    static const char *const axes[] = {"x", "y", "z", "w"};
    for (int i = 0; i < 4; i++) {
        lua_pushnumber(L, smp.v[i]);
        lua_setfield(L, -2, axes[i]);
    }
    lua_pushinteger(L, smp.quality);
    lua_setfield(L, -2, "quality");
    lua_pushinteger(L, smp.missed);
    lua_setfield(L, -2, "missed");
    lua_pushinteger(L, smp.t_us);
    lua_setfield(L, -2, "t_us");
    return 1;
}

static int l_sensor_close(lua_State *L)
{
    return close_handle(L, H_SENSOR);
}

/* storage: the app's own save slots ------------------------------------------------------------ */

static int l_save(lua_State *L)
{
    HOST_BEGIN(L);
    const char *slot = luaL_checkstring(L, 1);
    size_t len;
    const char *data = luaL_checklstring(L, 2, &len);
    const giii_lua_host_t *lh = a->rt->host;
    giii_err_t err = lh->save_write == NULL ? GIII_ERR_UNSUPPORTED
                     : len > MAX_SAVE       ? GIII_ERR_INVALID_ARG
                                            : lh->save_write(lh->ctx, a->id, slot, data, len);
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_load_slot(lua_State *L)
{
    HOST_BEGIN(L);
    const char *slot = luaL_checkstring(L, 1);
    const giii_lua_host_t *lh = a->rt->host;
    giii_err_t err = GIII_ERR_UNSUPPORTED;
    size_t got = 0;
    if (lh->save_read != NULL) {
        luaL_Buffer b;
        char *buf = luaL_buffinitsize(L, &b, MAX_SAVE);
        err = lh->save_read(lh->ctx, a->id, slot, buf, MAX_SAVE, &got);
        luaL_pushresultsize(&b, err == GIII_OK ? got : 0);
    }
    HOST_END();
    return err != GIII_OK ? fail(L, err) : 1;
}

static int l_remove_slot(lua_State *L)
{
    HOST_BEGIN(L);
    const char *slot = luaL_checkstring(L, 1);
    const giii_lua_host_t *lh = a->rt->host;
    giii_err_t err =
        lh->save_remove != NULL ? lh->save_remove(lh->ctx, a->id, slot) : GIII_ERR_UNSUPPORTED;
    HOST_END();
    if (err != GIII_OK) {
        return fail(L, err);
    }
    lua_pushboolean(L, 1);
    return 1;
}

/* --- building an app's state -------------------------------------------------------------------
 */

static void set_funcs(lua_State *L, const char *name, const luaL_Reg *fns)
{
    lua_newtable(L);
    luaL_setfuncs(L, fns, 0);
    lua_setfield(L, -2, name);
}

static void set_int(lua_State *L, const char *name, lua_Integer v)
{
    lua_pushinteger(L, v);
    lua_setfield(L, -2, name);
}

/* The small UI helper every example uses: plain Lua over giii.gfx (charged like app code). */
static const char k_ui[] =
    "local gfx = giii.gfx\n"
    "local ui = {}\n"
    "ui.fg, ui.bg, ui.accent = 0xFFFF, gfx.rgb(14, 18, 30), gfx.rgb(60, 140, 255)\n"
    "function ui.button(x, y, w, h, label)\n"
    "  local b = {x = x, y = y, w = w, h = h, label = label}\n"
    "  function b:draw(pressed)\n"
    "    gfx.fill(self.x, self.y, self.w, self.h, pressed and ui.fg or ui.accent)\n"
    "    gfx.text(self.x + 8, self.y + (self.h - 12) // 2, self.label, pressed and ui.bg or "
    "ui.fg)\n"
    "  end\n"
    "  function b:hit(ev)\n"
    "    return ev.x ~= nil and ev.x >= self.x and ev.x < self.x + self.w and ev.y >= self.y and\n"
    "      ev.y < self.y + self.h\n"
    "  end\n"
    "  return b\n"
    "end\n"
    "function ui.label(x, y, text, color) gfx.text(x, y, text, color or ui.fg) end\n"
    "return ui\n";

static int setup_state(lua_State *L)
{
    app_t *a = lua_touserdata(L, 1);
    static const luaL_Reg libs[] = {{LUA_GNAME, luaopen_base},
                                    {LUA_COLIBNAME, luaopen_coroutine},
                                    {LUA_TABLIBNAME, luaopen_table},
                                    {LUA_STRLIBNAME, luaopen_string},
                                    {LUA_MATHLIBNAME, luaopen_math},
                                    {LUA_UTF8LIBNAME, luaopen_utf8},
                                    {NULL, NULL}};
    for (const luaL_Reg *l = libs; l->func != NULL; l++) {
        luaL_requiref(L, l->name, l->func, 1);
        lua_pop(L, 1);
    }
    if (a->rt->deterministic) {
        lua_getglobal(L, "math");
        lua_getfield(L, -1, "randomseed");
        lua_pushinteger(L, a->rt->deterministic_seed);
        lua_pushinteger(L, 0);
        lua_call(L, 2, 0);
        lua_pop(L, 1);
    }
    lua_pushglobaltable(L);
    /* nothing that reaches files, bytecode or the interpreter's internals */
    static const char *const drop[] = {"dofile", "loadfile", NULL};
    for (int i = 0; drop[i] != NULL; i++) {
        lua_pushnil(L);
        lua_setfield(L, -2, drop[i]);
    }
    (void)lua_getfield(L, -1, "load");
    lua_pushcclosure(L, l_load, 1);
    lua_setfield(L, -2, "load");
    (void)lua_getfield(L, -1, "setmetatable");
    lua_pushcclosure(L, l_setmetatable, 1);
    lua_setfield(L, -2, "setmetatable");
    lua_pushcfunction(L, l_xpcall);
    lua_setfield(L, -2, "xpcall");
    (void)lua_getfield(L, -1, "coroutine");
    (void)lua_getfield(L, -1, "close");
    lua_pushcclosure(L, l_co_close, 1);
    lua_setfield(L, -2, "close");
    if (luaL_loadbufferx(L, k_wrap, sizeof(k_wrap) - 1, "=coroutine.wrap", "t") != LUA_OK) {
        return lua_error(L);
    }
    lua_call(L, 0, 1);
    lua_setfield(L, -2, "wrap");
    lua_pop(L, 1);
    lua_pushcfunction(L, l_print);
    lua_setfield(L, -2, "print");
    lua_pushcfunction(L, l_require);
    lua_setfield(L, -2, "require");
    (void)lua_getfield(L, -1, "string");
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
    lua_pop(L, 1);

    lua_newtable(L); /* giii */
    static const luaL_Reg top[] = {
        {"abi_version", l_abi}, {"feature", l_feature}, {"exit", l_exit}, {"on", l_on},
        {"log", l_log},         {"share", l_share},     {NULL, NULL}};
    luaL_setfuncs(L, top, 0);
    static const luaL_Reg time[] = {{"us", l_time_us}, {"ms", l_time_ms}, {NULL, NULL}};
    set_funcs(L, "time", time);
    static const luaL_Reg timer[] = {
        {"after", l_after}, {"every", l_every}, {"cancel", l_cancel}, {NULL, NULL}};
    set_funcs(L, "timer", timer);
    static const luaL_Reg gfx[] = {
        {"size", l_gfx_size},           {"rgb", l_gfx_rgb},   {"clear", l_gfx_clear},
        {"fill", l_gfx_fill},           {"rect", l_gfx_rect}, {"line", l_gfx_line},
        {"text", l_gfx_text},           {"clip", l_gfx_clip}, {"blit", l_gfx_blit},
        {"present", l_gfx_present},     {"sprite", l_sprite}, {"sprite_set", l_sprite_set},
        {"sprite_free", l_sprite_free}, {NULL, NULL}};
    set_funcs(L, "gfx", gfx);
    static const luaL_Reg audio[] = {{"open", l_pcm_open},       {"write", l_pcm_write},
                                     {"tone", l_pcm_tone},       {"close", l_pcm_close},
                                     {"mic_open", l_mic_open},   {"mic_read", l_mic_read},
                                     {"mic_close", l_mic_close}, {NULL, NULL}};
    set_funcs(L, "audio", audio);
    static const luaL_Reg camera[] = {{"open", l_cam_open},
                                      {"copy", l_cam_copy},
                                      {"release", l_cam_release},
                                      {"close", l_cam_close},
                                      {NULL, NULL}};
    set_funcs(L, "camera", camera);
    (void)lua_getfield(L, -1, "camera");
    set_int(L, "RGB565", GIII_PIX_RGB565);
    set_int(L, "GRAY8", GIII_PIX_GRAY8);
    set_int(L, "YUV422", GIII_PIX_YUV422);
    lua_pop(L, 1);
    static const luaL_Reg sensors[] = {
        {"open", l_sensor_open}, {"read", l_sensor_read}, {"close", l_sensor_close}, {NULL, NULL}};
    set_funcs(L, "sensors", sensors);
    static const luaL_Reg storage[] = {
        {"save", l_save}, {"load", l_load_slot}, {"remove", l_remove_slot}, {NULL, NULL}};
    set_funcs(L, "storage", storage);
    static const luaL_Reg usb[] = {
        {"mode", l_usb_mode}, {"open", l_usb_open}, {"close", l_usb_close},
        {"pad", l_usb_pad},   {"keys", l_usb_keys}, {"midi", l_usb_midi},
        {NULL, NULL}};
    set_funcs(L, "usb", usb);
    static const luaL_Reg busf[] = {
        {"ports", l_bus_ports}, {"open", l_bus_open}, {"close", l_bus_close},
        {"i2c", l_bus_i2c},     {"read", l_bus_read}, {"write", l_bus_write},
        {"send", l_bus_send},   {"recv", l_bus_recv}, {NULL, NULL}};
    set_funcs(L, "bus", busf);
    static const luaL_Reg devf[] = {{"list", l_dev_list},
                                    {"find", l_dev_find},
                                    {"provide", l_dev_provide},
                                    {"publish", l_dev_publish},
                                    {NULL, NULL}};
    set_funcs(L, "devices", devf);
    lua_newtable(L); /* giii.input: button codes */
    static const char *const buttons[] = {"UP", "DOWN", "LEFT",  "RIGHT",  "A",
                                          "B",  "X",    "Y",     "L",      "R",
                                          "L2", "R2",   "START", "SELECT", NULL};
    for (int i = 0; buttons[i] != NULL; i++) {
        set_int(L, buttons[i], GIII_BTN_UP + i);
    }
    lua_setfield(L, -2, "input");
    giii_lua_network_register(L, apph(a)->network, a->id);
    lua_setglobal(L, "giii");

    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, K_HANDLERS);
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, K_TIMERS);
    lua_newtable(L); /* loaded modules; "giii.ui" is built in */
    if (luaL_loadbufferx(L, k_ui, sizeof(k_ui) - 1, "=giii.ui", "t") != LUA_OK) {
        return lua_error(L);
    }
    lua_call(L, 0, 1);
    lua_setfield(L, -2, "giii.ui");
    lua_setfield(L, LUA_REGISTRYINDEX, K_LOADED);

    const uint8_t *data;
    uint32_t len;
    if (!bundle_find(a->image, a->image_len, a->entry, &data, &len)) {
        return luaL_error(L, "entry %s is not in the bundle", a->entry);
    }
    char chunk[136];
    (void)snprintf(chunk, sizeof(chunk), "@%s", a->entry);
    if (luaL_loadbufferx(L, (const char *)data, len, chunk, "t") != LUA_OK) {
        return lua_error(L);
    }
    lua_setfield(L, LUA_REGISTRYINDEX, K_MAIN);
    return 0;
}

static void close_state(app_t *a)
{
    if (a->L == NULL) {
        return;
    }
    giii_net_app_owner_exit(apph(a)->network, a->id);
    /* finalizers (__gc) run during lua_close: they get no budget at all */
    a->over = true;
    lua_sethook(a->L, hook, LUA_MASKCOUNT, 1);
    lua_close(a->L);
    a->L = NULL;
}

static giii_err_t open_state(app_t *a, char *why, size_t why_len)
{
    a->L = lua_newstate(l_alloc, a);
    if (a->L == NULL) {
        (void)snprintf(why, why_len, "out of memory (budget)");
        return GIII_ERR_NO_MEM;
    }
    uintptr_t self = (uintptr_t)a; /* coroutines get a copy of this space (Lua manual) */
    memcpy(lua_getextraspace(a->L), &self, sizeof(self));
    a->steps = 0;
    a->over = false;
    lua_sethook(a->L, hook, LUA_MASKCOUNT, HOOK_EVERY);
    giii_err_t err = protected_call(a, setup_state, a);
    if (err != GIII_OK) {
        (void)snprintf(why, why_len, "%s", a->st.last_error[0] ? a->st.last_error : "setup failed");
        close_state(a);
    }
    return err;
}

static giii_err_t set_image(app_t *a, const uint8_t *img, size_t len)
{
    if (a->image != NULL) {
        app_free(a, a->image, a->image_len);
        a->image = NULL;
    }
    a->image = app_alloc(a, len);
    if (a->image == NULL) {
        return GIII_ERR_NO_MEM;
    }
    memcpy(a->image, img, len);
    a->image_len = len;
    return GIII_OK;
}

/* --- delivering events
 * ---------------------------------------------------------------------------- */

typedef struct {
    app_t *a;
    const giii_event_t *ev;
    const char *handler; /* NULL: run the main chunk */
    uint32_t timer_id;
} call_t;

/* Pushes the handler (false when there is none). */
static bool push_handler(lua_State *L, const char *name)
{
    (void)lua_getfield(L, LUA_REGISTRYINDEX, K_HANDLERS);
    (void)lua_getfield(L, -1, name);
    lua_remove(L, -2);
    if (lua_isfunction(L, -1)) {
        return true;
    }
    lua_pop(L, 1);
    return false;
}

static void push_input(lua_State *L, const giii_event_t *ev)
{
    static const char *const kinds[] = {"",     "touch", "pointer", "gesture", "button",
                                        "axis", "text",  "action",  "device"};
    static const char *const phases[] = {"", "down", "move", "up", "cancel"};
    uint32_t a = (uint32_t)ev->a;
    uint8_t kind = (uint8_t)(a & 0xFF), phase = (uint8_t)((a >> 8) & 0xFF);
    uint16_t code = (uint16_t)(a >> 16);
    lua_createtable(L, 0, 8);
    lua_pushstring(L, kind < 9 ? kinds[kind] : "other");
    lua_setfield(L, -2, "kind");
    if (phase > 0 && phase < 5) {
        lua_pushstring(L, phases[phase]);
        lua_setfield(L, -2, "phase");
    }
    lua_pushinteger(L, code);
    lua_setfield(L, -2, "code");
    if (kind == 1 || kind == 2 || kind == 3) {
        lua_pushinteger(L, (int16_t)((uint32_t)ev->b & 0xFFFF));
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, (int16_t)((uint32_t)ev->b >> 16));
        lua_setfield(L, -2, "y");
    } else {
        lua_pushinteger(L, ev->b);
        lua_setfield(L, -2, "value");
    }
    lua_pushinteger(L, ev->t_us);
    lua_setfield(L, -2, "t_us");
}

static int dispatch(lua_State *L)
{
    call_t *c = lua_touserdata(L, 1);
    const giii_event_t *ev = c->ev;
    if (c->handler == NULL) {
        (void)lua_getfield(L, LUA_REGISTRYINDEX, K_MAIN);
        lua_call(L, 0, 0);
        return 0;
    }
    if (c->timer_id != 0) {
        (void)lua_getfield(L, LUA_REGISTRYINDEX, K_TIMERS);
        (void)lua_rawgeti(L, -1, c->timer_id);
        if (lua_isfunction(L, -1)) {
            lua_pushinteger(L, c->timer_id);
            lua_call(L, 1, 0);
        }
        return 0;
    }
    if (!push_handler(L, c->handler)) {
        return 0;
    }
    int n = 0;
    switch (ev->type) {
    case GIII_EVT_INPUT:
        push_input(L, ev);
        n = 1;
        break;
    case GIII_EVT_TICK:
        lua_pushinteger(L, ev->t_us);
        n = 1;
        break;
    case GIII_EVT_SENSOR:
        lua_pushinteger(L, ev->handle);
        lua_pushinteger(L, ev->a);
        lua_pushinteger(L, ev->b);
        n = 3;
        break;
    case GIII_EVT_INTENT: {
        /* {action, type, data, sender}; read once, released after the handler */
        const giii_intent_rec_t *rec = NULL;
        giii_supervisor_t *sup = c->a->rt->sup;
        if (sup == NULL || giii_sup_read_intent(sup, c->a->id, ev->handle, &rec) != GIII_OK) {
            lua_pop(L, 1);
            return 0;
        }
        lua_createtable(L, 0, 4);
        lua_pushstring(L, rec->action);
        lua_setfield(L, -2, "action");
        lua_pushstring(L, rec->type);
        lua_setfield(L, -2, "type");
        lua_pushlstring(L, (const char *)rec->data, rec->len);
        lua_setfield(L, -2, "data");
        lua_pushinteger(L, rec->sender);
        lua_setfield(L, -2, "sender");
        lua_call(L, 1, 0);
        (void)giii_sup_done_intent(sup, c->a->id, ev->handle);
        return 0;
    }
    case CAMERA_EVENT:
        lua_pushinteger(L, ev->a); /* GIII_CAM_EV_* */
        lua_pushinteger(L, ev->handle);
        lua_pushinteger(L, ev->b);
        n = 3;
        break;
    default:
        if (strcmp(c->handler, "event") == 0) {
            lua_pushinteger(L, ev->type);
            n = 1;
        }
        lua_pushinteger(L, ev->a);
        lua_pushinteger(L, ev->b);
        lua_pushinteger(L, ev->handle);
        lua_pushinteger(L, ev->t_us);
        n += 4;
        break;
    }
    lua_call(L, n, 0);
    return 0;
}

static const char *handler_for(uint16_t type)
{
    switch (type) {
    case GIII_EVT_INPUT:
        return "input";
    case GIII_EVT_TICK:
        return "tick";
    case GIII_EVT_FOREGROUND:
        return "foreground";
    case GIII_EVT_BACKGROUND:
        return "background";
    case GIII_EVT_SUSPEND:
        return "suspend";
    case GIII_EVT_RESUME:
        return "resume";
    case GIII_EVT_STOP:
        return "stop";
    case GIII_EVT_SENSOR:
        return "sensor";
    case CAMERA_EVENT:
        return "camera";
    case GIII_EVT_LOW_MEMORY:
        return "low_memory";
    case GIII_EVT_STORAGE_CHANGED:
        return "storage";
    case GIII_EVT_TIME_CHANGED:
        return "time";
    case GIII_EVT_POWER:
        return "power";
    case GIII_EVT_INTENT:
        return "intent";
    default:
        return "event";
    }
}

static giii_err_t fire_timers(app_t *a, const giii_event_t *ev)
{
    int64_t now = now_us(a);
    for (int fired = 0; fired < MAX_TIMERS_PER_EVENT; fired++) {
        int due = -1;
        for (int i = 0; i < GIII_LUA_MAX_TIMERS; i++) {
            if (a->timers[i].used && a->timers[i].due_us <= now &&
                (due < 0 || a->timers[i].due_us < a->timers[due].due_us)) {
                due = i;
            }
        }
        if (due < 0) {
            return GIII_OK;
        }
        timer_t_ *t = &a->timers[due];
        uint32_t id = t->id;
        if (t->every_ms != 0) {
            t->due_us += (int64_t)t->every_ms * 1000;
            if (t->due_us <= now) {
                t->due_us = now + (int64_t)t->every_ms * 1000; /* fell behind: skip, do not burst */
            }
        }
        call_t c = {.a = a, .ev = ev, .handler = "timer", .timer_id = id};
        giii_err_t err = protected_call(a, dispatch, &c);
        if (t->used && t->id == id && t->every_ms == 0) {
            drop_timer(a, a->L, due); /* a one-shot is gone after it ran */
        }
        if (err != GIII_OK) {
            return err;
        }
    }
    return GIII_OK;
}

/* --- runtime adapter -------------------------------------------------------------------------- */

static giii_err_t validate(void *ctx, const giii_app_desc_t *app, char *why, size_t why_len)
{
    return giii_lua_check_bundle(ctx, app->image, app->image_size, app->entry, why, why_len);
}

static void destroy_app(app_t *a)
{
    release_all(a);
    /* its bus leases and what it provided go with it (#26) */
    const giii_lua_host_t *lh = a->rt->host;
    giii_bus_t *b = lh->bus != NULL ? lh->bus(lh->ctx) : NULL;
    giii_devreg_t *r = lh->devices != NULL ? lh->devices(lh->ctx) : NULL;
    if (b != NULL) {
        giii_bus_release_owner(b, a->id);
    }
    if (r != NULL) {
        giii_devreg_drop_provider(r, a->id);
    }
    close_state(a);
    app_free(a, a->batch, BATCH_MAX);
    a->batch = NULL;
    app_free(a, a->image, a->image_len);
    a->image = NULL;
    const giii_wasm_host_t *h = apph(a);
    if (h->app_exit != NULL) {
        h->app_exit(h->ctx, a->id);
    }
    a->rt->last_exit = a->st;
    free(a);
}

static giii_err_t create(void *ctx, giii_app_instance_t *inst, void **state)
{
    giii_lua_runtime_t *rt = ctx;
    const giii_app_desc_t *d = inst->desc;
    char why[160] = "";
    giii_err_t err = giii_lua_check_bundle(rt, d->image, d->image_size, d->entry, why, sizeof(why));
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
    (void)snprintf(a->entry, sizeof(a->entry), "%s", d->entry);
    (void)giii_htable_init(&a->handles, a->slots, HANDLES);
    err = set_image(a, d->image, d->image_size);
    if (err == GIII_OK) {
        err = open_state(a, why, sizeof(why));
    }
    if (err != GIII_OK) {
        destroy_app(a);
        return err;
    }
    *state = a;
    return GIII_OK;
}

static giii_err_t deliver(void *ctx, giii_app_instance_t *inst, void *state, const giii_event_t *ev)
{
    giii_lua_runtime_t *rt = ctx;
    app_t *a = state;
    if (a->L == NULL) {
        return GIII_ERR_CORRUPT; /* a reload failed half way */
    }
    begin_event(a);
    a->st.events++;
    giii_err_t err;
    if (ev->type == GIII_EVT_START) {
        call_t c = {.a = a, .ev = ev, .handler = NULL};
        err = protected_call(a, dispatch, &c);
    } else {
        call_t c = {.a = a, .ev = ev, .handler = handler_for(ev->type)};
        err = protected_call(a, dispatch, &c);
    }
    if (err == GIII_OK && ev->type != GIII_EVT_STOP) {
        err = fire_timers(a, ev);
    }
    if (err == GIII_ERR_CANCELLED && a->exiting) {
        giii_sup_stop(rt->sup, inst->id, a->exit_code == 0 ? GIII_OK : GIII_ERR_IO);
        return GIII_OK;
    }
    if (ev->type == GIII_EVT_STOP && err != GIII_ERR_TIMEOUT) {
        return GIII_OK; /* a stop is acknowledged even if the app's handler failed */
    }
    return err; /* the supervisor fails the app (and goes HOME) */
}

static giii_err_t interrupt(void *ctx, giii_app_instance_t *inst, void *state)
{
    (void)ctx;
    (void)inst;
    app_t *a = state;
    a->interrupted = true; /* the hook raises at the next check */
    if (a->L != NULL) {
        lua_sethook(a->L, hook, LUA_MASKCOUNT, 1); /* signal-safe per the Lua manual */
    }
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

static app_t *app_of_owner(giii_lua_runtime_t *rt, giii_owner_t app, giii_app_instance_t **out)
{
    giii_app_instance_t *inst = rt->sup != NULL ? giii_sup_app(rt->sup, app) : NULL;
    if (inst == NULL || inst->runtime != &rt->runtime || inst->rt_state == NULL) {
        return NULL;
    }
    if (out != NULL) {
        *out = inst;
    }
    return inst->rt_state;
}

giii_err_t giii_lua_reload(giii_lua_runtime_t *rt, giii_owner_t app, const uint8_t *img, size_t len,
                           char *why, size_t why_len)
{
    giii_app_instance_t *inst = NULL;
    app_t *a = app_of_owner(rt, app, &inst);
    if (a == NULL) {
        (void)snprintf(why, why_len, "no Lua app %u is running", (unsigned)app);
        return GIII_ERR_NOT_FOUND;
    }
    giii_err_t err = giii_lua_check_bundle(rt, img, len, a->entry, why, why_len);
    if (err != GIII_OK) {
        return err; /* the old code keeps running */
    }
    /* everything the old code held goes: handles (and the leases behind them), timers, state */
    release_all(a);
    close_state(a);
    memset(a->timers, 0, sizeof(a->timers));
    a->batch_len = 0;
    a->nbatch_sprites = 0;
    a->interrupted = false;
    a->st.reloads++;
    err = set_image(a, img, len);
    if (err == GIII_OK) {
        err = open_state(a, why, why_len);
    }
    if (err == GIII_OK) {
        begin_event(a);
        call_t c = {.a = a, .handler = NULL};
        err = protected_call(a, dispatch, &c);
        if (err == GIII_OK && inst->state == GIII_APP_FOREGROUND) {
            giii_event_t fg = {.type = GIII_EVT_FOREGROUND, .t_us = now_us(a)};
            call_t f = {.a = a, .ev = &fg, .handler = "foreground"};
            err = protected_call(a, dispatch, &f);
        }
        if (err != GIII_OK) {
            (void)snprintf(why, why_len, "%s", a->st.last_error);
        }
    }
    return err;
}

giii_err_t giii_lua_runtime_init(giii_lua_runtime_t *rt, giii_supervisor_t *sup,
                                 const giii_lua_host_t *host)
{
    if (rt == NULL || host == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(rt, 0, sizeof(*rt));
    rt->sup = sup;
    rt->host = host;
    rt->steps_per_event = DEFAULT_STEPS;
    rt->max_bundle = DEFAULT_MAX_BUNDLE;
    rt->runtime.name = "lua";
    rt->runtime.isolated = true;
    rt->runtime.interruptible = true;
    rt->runtime.validate = validate;
    rt->runtime.create = create;
    rt->runtime.deliver = deliver;
    rt->runtime.interrupt = interrupt;
    rt->runtime.destroy = destroy;
    rt->runtime.ctx = rt;
    return GIII_OK;
}

giii_err_t giii_lua_stats(giii_lua_runtime_t *rt, giii_owner_t app, giii_lua_stats_t *out)
{
    app_t *a = app_of_owner(rt, app, NULL);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    *out = a->st;
    return GIII_OK;
}
