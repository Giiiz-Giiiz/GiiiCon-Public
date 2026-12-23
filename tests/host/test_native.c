/*
 * Native ELF apps (#11) on the host: the checker runs on real ESP32-S3 builds
 * (tests/fixtures/native, built by build.sh), and the runtime runs with a stand-in loader
 * whose "native code" is C in this file calling the exported ABI through the symbol table,
 * exactly as relocated code would.
 */
#include "giii/gfx/font.h"
#include "giii/native/runtime.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii_test.h"

static long read_host_file(const char *path, uint8_t **out)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *out = malloc((size_t)n);
    if (fread(*out, 1, (size_t)n, f) != (size_t)n) {
        n = -1;
    }
    fclose(f);
    return n;
}

static uint8_t *fixture(const char *name, size_t *len)
{
    char p[256];
    (void)snprintf(p, sizeof(p), "%s/native/%s", GIII_FIXTURES, name);
    uint8_t *b = NULL;
    long n = read_host_file(p, &b);
    CHECK(n > 0);
    *len = n > 0 ? (size_t)n : 0;
    return b;
}

/* --- the checker on real builds ---------------------------------------------------------- */

static void test_inspect_real_builds(void)
{
    struct {
        const char *file;
        giii_err_t want;
        const char *why;
    } cases[] = {
        {"hello.elf", GIII_OK, ""},
        {"expert.elf", GIII_OK, ""},
        {"noexpert.elf", GIII_ERR_INCOMPATIBLE, "expert API symbol"},
        {"printf.elf", GIII_ERR_INCOMPATIBLE, "imports printf"},
        {"big.elf", GIII_ERR_NO_SPACE, "256 KB"},
        {"ctor.elf", GIII_ERR_UNSUPPORTED, "constructors"},
        {"noabi.elf", GIII_ERR_INCOMPATIBLE, ".giii.abi"},
        {"bad-major.elf", GIII_ERR_INCOMPATIBLE, "built for native ABI 2.0"},
        {"new-minor.elf", GIII_ERR_INCOMPATIBLE, "update the OS"},
        {"bad-hash.elf", GIII_ERR_INCOMPATIBLE, "symbol list"},
        {"unknown-reloc.elf", GIII_ERR_UNSUPPORTED, "unknown relocation type 1"},
        {"wild-reloc.elf", GIII_ERR_CORRUPT, "outside the sections the loader copies"},
        {"truncated.elf", GIII_ERR_CORRUPT, ""},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t n;
        uint8_t *b = fixture(cases[i].file, &n);
        char why[200] = "";
        giii_native_info_t info;
        giii_err_t err = giii_native_inspect(b, n, NULL, &info, why, sizeof(why));
        if (err != cases[i].want) {
            fprintf(stderr, "  %s: %s (%s)\n", cases[i].file, giii_err_name(err), why);
        }
        CHECK(err == cases[i].want);
        CHECK_CONTAINS(why, cases[i].why);
        if (strcmp(cases[i].file, "hello.elf") == 0) {
            CHECK(info.abi_major == 1 && info.abi_minor == 0 && !info.expert);
            CHECK(info.imports == 7 && info.text_bytes > 0 && info.data_bytes > 0);
        }
        if (strcmp(cases[i].file, "expert.elf") == 0) {
            CHECK(info.expert && info.uses_expert);
        }
        free(b);
    }
    /* every single-byte corruption of the headers is refused or still consistent */
    size_t n;
    uint8_t *b = fixture("hello.elf", &n);
    int refused = 0;
    for (size_t off = 0; off < 64; off++) {
        uint8_t keep = b[off];
        b[off] ^= 0xA5;
        char why[200];
        giii_native_info_t info;
        refused += giii_native_inspect(b, n, NULL, &info, why, sizeof(why)) != GIII_OK;
        b[off] = keep;
    }
    CHECK(refused > 20);
    free(b);
}

static void test_symbol_list_matches_the_sdk(void)
{
    size_t n = 0;
    const giii_native_export_t *ex = giii_native_exports(&n);
    CHECK(n > 60);
    for (size_t i = 0; i < n; i++) {
        CHECK(ex[i].addr != NULL);
        CHECK(giii_native_symbol(ex[i].name, ex[i].expert) == ex[i].addr);
    }
    CHECK(giii_native_symbol("printf", false) == NULL);
    CHECK(giii_native_symbol("giii_task_create", false) == NULL); /* expert only */
    uint8_t h[16];
    static const uint8_t want[16] = GIII_NATIVE_SYMBOLS_1_0; /* from symbols.txt */
    CHECK(giii_native_symbols_hash(0, h) && memcmp(h, want, 16) == 0);
    CHECK(!giii_native_symbols_hash(1, h));
}

/* --- the runtime with a stand-in loader --------------------------------------------------- */

static giii_platform_fake_t fake;
static giii_platform_t plat;
static giii_supervisor_t sup;
static giii_app_instance_t apps[4];
static giii_native_runtime_t rt;
static uint16_t screen_px[320 * 240];
static giii_canvas_t screen;
static uint32_t grant = GIII_PERM_NATIVE;

static struct {
    int loads, unloads;
    int presents, logs;
    char last_log[160];
    int pcm_open, pcm_close, cam_open, cam_close, sensor_open, sensor_close;
    int tasks_started;
    bool task_stuck;
    int reboots;
    char running[4][65]; /* crash marks */
    bool disabled;
    int64_t now;
    const giii_native_app_t *next_app; /* what the next "ELF" returns from giii_native_main */
} h;

static const giii_native_app_t *s_entry_app;
static const giii_native_app_t *entry_fn(void)
{
    return s_entry_app;
}

static giii_err_t fake_load(void *ctx, const uint8_t *elf, size_t len, void **module,
                            giii_native_main_fn *entry, char *why, size_t why_len)
{
    (void)ctx;
    (void)elf;
    (void)len;
    (void)why;
    (void)why_len;
    h.loads++;
    *module = malloc(64); /* the code and data the real loader would hold */
    s_entry_app = h.next_app;
    *entry = entry_fn;
    return GIII_OK;
}

static void fake_unload(void *ctx, void *module)
{
    (void)ctx;
    h.unloads++;
    free(module);
}

static giii_err_t fake_task_start(void *ctx, void (*fn)(void *), void *arg, uint32_t stack,
                                  int32_t prio, void *app, void **task)
{
    (void)ctx;
    (void)fn;
    (void)arg;
    (void)stack;
    (void)prio;
    (void)app;
    h.tasks_started++;
    *task = &h;
    return GIII_OK;
}

static bool fake_task_join(void *ctx, void *task, uint32_t ms)
{
    (void)ctx;
    (void)task;
    (void)ms;
    return !h.task_stuck;
}

static void *fake_dma_alloc(void *ctx, size_t n)
{
    (void)ctx;
    return malloc(n);
}

static void fake_dma_free(void *ctx, void *p)
{
    (void)ctx;
    free(p);
}

static const giii_native_loader_t loader = {.load = fake_load,
                                            .unload = fake_unload,
                                            .task_start = fake_task_start,
                                            .task_join = fake_task_join,
                                            .dma_alloc = fake_dma_alloc,
                                            .dma_free = fake_dma_free};

static void hlog(void *ctx, giii_owner_t o, int level, const char *msg, size_t len)
{
    (void)ctx;
    (void)o;
    (void)level;
    h.logs++;
    (void)snprintf(h.last_log, sizeof(h.last_log), "%.*s", (int)len, msg);
}

static giii_canvas_t *surface(void *ctx, giii_owner_t o)
{
    (void)ctx;
    (void)o;
    return &screen;
}

static void present(void *ctx, giii_owner_t o, giii_rect_t r)
{
    (void)ctx;
    (void)o;
    (void)r;
    h.presents++;
}

static giii_err_t pcm_open(void *ctx, giii_owner_t o, uint32_t rate, uint8_t ch, void **s)
{
    (void)ctx;
    (void)o;
    (void)rate;
    (void)ch;
    h.pcm_open++;
    *s = &h;
    return GIII_OK;
}

static giii_err_t pcm_write(void *ctx, void *s, const int16_t *pcm, uint32_t frames, uint32_t *acc)
{
    (void)ctx;
    (void)s;
    (void)pcm;
    *acc = frames;
    return GIII_OK;
}

static void pcm_close(void *ctx, void *s)
{
    (void)ctx;
    (void)s;
    h.pcm_close++;
}

static giii_err_t cam_open(void *ctx, giii_owner_t o, const giii_cam_mode_t *m)
{
    (void)ctx;
    (void)o;
    (void)m;
    h.cam_open++;
    return GIII_OK;
}

static giii_err_t cam_copy(void *ctx, giii_owner_t o, uint16_t f, const giii_img_rect_t *r,
                           uint8_t fmt, uint8_t *dst, size_t cap, size_t *len)
{
    (void)ctx;
    (void)o;
    (void)f;
    (void)fmt;
    size_t n = (size_t)r->w * r->h;
    if (n > cap) {
        return GIII_ERR_OVERFLOW;
    }
    memset(dst, 9, n);
    *len = n;
    return GIII_OK;
}

static giii_err_t cam_release(void *ctx, giii_owner_t o, uint16_t f)
{
    (void)ctx;
    (void)o;
    (void)f;
    return GIII_OK;
}

static void cam_close(void *ctx, giii_owner_t o)
{
    (void)ctx;
    (void)o;
    h.cam_close++;
}

static giii_err_t sensor_open(void *ctx, giii_owner_t o, uint8_t s, uint16_t hz, uint16_t *sub)
{
    (void)ctx;
    (void)o;
    (void)hz;
    h.sensor_open++;
    *sub = s;
    return GIII_OK;
}

static giii_err_t sensor_read(void *ctx, giii_owner_t o, uint16_t sub, giii_sensor_sample_t *out)
{
    (void)ctx;
    (void)o;
    (void)sub;
    out->v[2] = -9.8f;
    out->t_us = 77;
    return GIII_OK;
}

static void sensor_close(void *ctx, giii_owner_t o, uint16_t sub)
{
    (void)ctx;
    (void)o;
    (void)sub;
    h.sensor_close++;
}

static giii_wasm_host_t apphost = {.log = hlog,
                                   .surface = surface,
                                   .present = present,
                                   .pcm_open = pcm_open,
                                   .pcm_write = pcm_write,
                                   .pcm_close = pcm_close,
                                   .cam_open = cam_open,
                                   .cam_copy = cam_copy,
                                   .cam_release = cam_release,
                                   .cam_close = cam_close};
static giii_lua_host_t services = {.app = &apphost,
                                   .sensor_open = sensor_open,
                                   .sensor_read = sensor_read,
                                   .sensor_close = sensor_close};

static void running(void *ctx, const char *id, bool on)
{
    (void)ctx;
    for (int i = 0; i < 4; i++) {
        if (on && h.running[i][0] == '\0') {
            (void)snprintf(h.running[i], sizeof(h.running[i]), "%s", id);
            return;
        }
        if (!on && strcmp(h.running[i], id) == 0) {
            h.running[i][0] = '\0';
            return;
        }
    }
}

static bool disabled(void *ctx, const char *id)
{
    (void)ctx;
    (void)id;
    return h.disabled;
}

static void reboot_recovery(void *ctx, const char *why)
{
    (void)ctx;
    (void)why;
    h.reboots++;
}

static const giii_native_host_t host = {.services = &services,
                                        .running = running,
                                        .disabled = disabled,
                                        .reboot_recovery = reboot_recovery};

static uint32_t perms_for(void *ctx, const giii_app_desc_t *d)
{
    (void)ctx;
    (void)d;
    return grant; /* what Native Trust (#6) granted at install */
}

static int64_t clock_us(void *ctx)
{
    (void)ctx;
    return h.now += 10;
}

static bool any_running(void)
{
    for (int i = 0; i < 4; i++) {
        if (h.running[i][0] != '\0') {
            return true;
        }
    }
    return false;
}

static void teardown(void)
{
    if (sup.apps == NULL) {
        return;
    }
    for (uint16_t i = 0; i < sup.cfg.max_apps; i++) {
        giii_app_instance_t *a = &sup.apps[i];
        if (a->used && a->state != GIII_APP_STOPPED && a->state != GIII_APP_FAILED) {
            (void)giii_sup_stop(&sup, a->id, GIII_OK);
        }
    }
    for (int i = 0; i < 8; i++) {
        fake.now_us += 2000000;
        giii_sup_tick(&sup);
    }
}

static void setup(void)
{
    teardown();
    memset(&h, 0, sizeof(h));
    grant = GIII_PERM_NATIVE;
    giii_platform_fake_init(&fake, &plat);
    giii_supervisor_config_t cfg = {.platform = &plat,
                                    .max_apps = 4,
                                    .mem_pool_bytes = 4u << 20,
                                    .stop_deadline_us = 1000000,
                                    .events_per_round = 8,
                                    .permissions_for = perms_for};
    CHECK(giii_sup_init(&sup, &cfg, apps) == GIII_OK);
    apphost.font = giii_font_builtin();
    giii_canvas_init(&screen, screen_px, 320, 240, 320);
    CHECK(giii_native_runtime_init(&rt, &sup, &host, &loader) == GIII_OK);
    rt.now_us = clock_us;
    CHECK(giii_sup_add_runtime(&sup, &rt.runtime) == GIII_OK);
}

static uint8_t *s_elf;
static size_t s_elf_len;
static giii_app_desc_t s_desc[4];

static giii_owner_t launch(int slot, const char *id, const giii_native_app_t *app, uint32_t perms,
                           giii_err_t *out_err)
{
    if (s_elf == NULL) {
        s_elf = fixture("hello.elf", &s_elf_len);
    }
    h.next_app = app;
    s_desc[slot] = (giii_app_desc_t){.id = id,
                                     .sdk_min = GIII_SDK_VERSION,
                                     .runtime = "native-elf",
                                     .mem_request = 256 * 1024,
                                     .mem_min = 64 * 1024,
                                     .permissions = perms,
                                     .image = s_elf,
                                     .image_size = s_elf_len};
    giii_owner_t o = GIII_OWNER_NONE;
    char why[200] = "";
    giii_err_t err = giii_sup_launch(&sup, &s_desc[slot], true, &o, why, sizeof(why));
    if (out_err != NULL) {
        *out_err = err;
    }
    for (int i = 0; err == GIII_OK && i < 3; i++) {
        giii_sup_tick(&sup);
    }
    return o;
}

static void post(giii_owner_t id, uint16_t type)
{
    giii_event_t e = {.type = type, .a = 2 | (3 << 8), .b = 5 | (6 << 16)};
    CHECK(giii_sup_post(&sup, id, &e) == GIII_OK);
    for (int i = 0; i < 3; i++) {
        giii_sup_tick(&sup);
    }
}

static void stop(giii_owner_t id)
{
    (void)giii_sup_stop(&sup, id, GIII_OK);
    for (int i = 0; i < 6; i++) {
        fake.now_us += 100000;
        giii_sup_tick(&sup);
    }
}

static uint8_t state_of(giii_owner_t id)
{
    return giii_sup_app(&sup, id)->state;
}

/* "Native code": calls the OS only through the exported symbol table, like relocated code. */
#define SYM(type, name) ((type)giii_native_symbol(#name, false))
#define XSYM(type, name) ((type)giii_native_symbol(#name, true))

typedef int32_t (*fi_t)(void);
typedef int32_t (*fii_t)(int32_t, int32_t);
typedef int32_t (*fi4_t)(int32_t, int32_t, int32_t, int32_t);
typedef void *(*fmalloc_t)(size_t);
typedef void (*ffree_t)(void *);
typedef void (*flog_t)(int32_t, const char *, uint32_t);

static int32_t busy_app_event(const giii_native_event_t *ev)
{
    if (ev->type == GIII_EVT_START) {
        /* everything an app could forget to give back */
        CHECK(SYM(fii_t, giii_pcm_open)(16000, 1) > 0);
        CHECK(SYM(fi4_t, giii_cam_open)(160, 120, 2, 10) > 0);
        CHECK(((int32_t(*)(const char *, int32_t))giii_native_symbol("giii_sensor_open", false))(
                  "accel", 50) > 0);
        for (int i = 0; i < 20; i++) {
            void *p = SYM(fmalloc_t, malloc)(1000 + (size_t)i);
            CHECK(p != NULL);
            memset(p, i, 1000);
        }
        uint16_t px[4] = {1, 2, 3, 4};
        CHECK(((int32_t(*)(int32_t, int32_t, const uint16_t *, uint32_t))giii_native_symbol(
                  "giii_sprite_create", false))(2, 2, px, 8) > 0);
        uint16_t *fb = NULL;
        int32_t stride = 0;
        CHECK(((int32_t(*)(uint16_t **, int32_t *))giii_native_symbol("giii_gfx_surface", false))(
                  &fb, &stride) == GIII_OK);
        fb[0] = 0xF800;
        CHECK(SYM(fi4_t, giii_gfx_present)(0, 0, 1, 1) == GIII_OK);
        const char msg[] = "busy native started";
        SYM(flog_t, giii_log)(1, msg, sizeof(msg) - 1);
    }
    return 0;
}

static const giii_native_app_t busy_app = {.on_event = busy_app_event};

static void test_load_unload_leaves_nothing(void)
{
    setup();
    for (int round = 0; round < 50; round++) {
        giii_owner_t id = launch(0, "dev.giiicon.tests.native", &busy_app, GIII_PERM_NATIVE, NULL);
        CHECK(state_of(id) == GIII_APP_FOREGROUND);
        if (round == 0) {
            CHECK_CONTAINS(h.last_log, "busy native started");
            CHECK(screen_px[0] == 0xF800 && h.presents == 1);
            giii_native_stats_t st;
            CHECK(giii_native_stats(&rt, id, &st) == GIII_OK);
            CHECK(st.heap_blocks >= 20 && st.mem_bytes > 20000);
            CHECK(any_running()); /* the crash guard is set while it lives */
        }
        stop(id);
        CHECK(state_of(id) == GIII_APP_STOPPED);
        CHECK(!any_running());
    }
    CHECK(h.loads == 50 && h.unloads == 50);
    CHECK(h.pcm_open == 50 && h.pcm_close == 50);
    CHECK(h.cam_open == 50 && h.cam_close == 50);
    CHECK(h.sensor_open == 50 && h.sensor_close == 50);
    CHECK(rt.last_exit.heap_blocks == 0 && rt.last_exit.mem_bytes == 0);
    CHECK(sup.mem_committed == 0);
}

static int32_t quiet_event(const giii_native_event_t *ev)
{
    (void)ev;
    return 0;
}

static const giii_native_app_t quiet_app = {.on_event = quiet_event};

static void test_native_trust_and_disabled_apps(void)
{
    setup();
    /* no Native Trust for this package: never loaded */
    grant = 0;
    giii_err_t err = GIII_OK;
    giii_owner_t id = launch(0, "dev.giiicon.tests.native", &quiet_app, GIII_PERM_NATIVE, &err);
    CHECK(err == GIII_ERR_DENIED || (id != GIII_OWNER_NONE && state_of(id) == GIII_APP_FAILED));
    CHECK(h.loads == 0);
    /* trusted, but it crashed the device before: refused until re-enabled */
    grant = GIII_PERM_NATIVE;
    h.disabled = true;
    id = launch(1, "dev.giiicon.tests.native", &quiet_app, GIII_PERM_NATIVE, &err);
    CHECK(err == GIII_ERR_DENIED || (id != GIII_OWNER_NONE && state_of(id) == GIII_APP_FAILED));
    CHECK(h.loads == 0);
    h.disabled = false;
    /* the expert API needs "experimental" as well */
    size_t n;
    uint8_t *expert = fixture("expert.elf", &n);
    s_desc[2] = (giii_app_desc_t){.id = "dev.giiicon.tests.expert",
                                  .sdk_min = GIII_SDK_VERSION,
                                  .runtime = "native-elf",
                                  .mem_request = 128 * 1024,
                                  .mem_min = 64 * 1024,
                                  .permissions = GIII_PERM_NATIVE,
                                  .image = expert,
                                  .image_size = n};
    h.next_app = &quiet_app;
    char why[200];
    err = giii_sup_launch(&sup, &s_desc[2], true, &id, why, sizeof(why));
    for (int i = 0; err == GIII_OK && i < 3; i++) {
        giii_sup_tick(&sup);
    }
    CHECK(err != GIII_OK || state_of(id) == GIII_APP_FAILED);
    CHECK(h.loads == 0);
    free(expert);
}

static int32_t failing_event(const giii_native_event_t *ev)
{
    return ev->type == GIII_EVT_INPUT ? 7 : 0;
}

static const giii_native_app_t failing_app = {.on_event = failing_event};

static int32_t exiting_event(const giii_native_event_t *ev)
{
    if (ev->type == GIII_EVT_INPUT) {
        ((void (*)(int32_t))giii_native_symbol("giii_exit", false))(0);
    }
    return 0;
}

static const giii_native_app_t exiting_app = {.on_event = exiting_event};

static void test_failure_and_exit(void)
{
    setup();
    giii_owner_t id = launch(0, "dev.giiicon.tests.native", &failing_app, GIII_PERM_NATIVE, NULL);
    post(id, GIII_EVT_INPUT);
    CHECK(state_of(id) == GIII_APP_FAILED);
    CHECK(giii_sup_app(&sup, id)->exit_reason == GIII_ERR_IO);
    CHECK_CONTAINS(h.last_log, "returned 7");
    CHECK(h.unloads == 1 && !any_running()); /* a reported failure is not a crash */
    id = launch(1, "dev.giiicon.tests.native.exit", &exiting_app, GIII_PERM_NATIVE, NULL);
    post(id, GIII_EVT_INPUT);
    for (int i = 0; i < 4; i++) {
        giii_sup_tick(&sup);
    }
    CHECK(state_of(id) == GIII_APP_STOPPED);
}

/* --- expert: tasks and providers ---------------------------------------------------------- */

static void worker(void *arg)
{
    (void)arg;
}

static int32_t task_event(const giii_native_event_t *ev)
{
    if (ev->type == GIII_EVT_START) {
        typedef int32_t (*ftask_t)(void (*)(void *), void *, uint32_t, int32_t);
        CHECK(XSYM(ftask_t, giii_task_create)(worker, NULL, 4096, 2) >= 0);
        CHECK(XSYM(fmalloc_t, giii_dma_alloc)(512) != NULL);
    }
    return 0;
}

static const giii_native_app_t task_app = {.on_event = task_event};

static void test_tasks_must_stop_before_unload(void)
{
    setup();
    uint32_t perms = GIII_PERM_NATIVE | GIII_PERM_EXPERIMENTAL_API;
    grant = perms;
    giii_owner_t id = launch(0, "dev.giiicon.tests.task", &task_app, perms, NULL);
    CHECK(h.tasks_started == 1);
    stop(id);
    CHECK(h.unloads == 1 && h.reboots == 0); /* the task returned: unloaded */
    CHECK(rt.last_exit.mem_bytes == 0);
    /* a task that ignores giii_task_should_stop: no unload under it, restart instead */
    id = launch(1, "dev.giiicon.tests.task2", &task_app, perms, NULL);
    h.task_stuck = true;
    stop(id);
    CHECK(h.reboots == 1);
    CHECK(h.unloads == 1); /* the code is still in place */
    h.task_stuck = false;
    giii_native_poll(&rt); /* the task finally returned: now it can go */
    CHECK(h.unloads == 2 && !any_running());
}

typedef struct {
    int32_t (*encode)(int32_t);
} codec_ops_t;

static int32_t times_two(int32_t v)
{
    return v * 2;
}

static const codec_ops_t codec = {.encode = times_two};

static int32_t provider_event(const giii_native_event_t *ev)
{
    if (ev->type == GIII_EVT_START) {
        typedef int32_t (*fprov_t)(const char *, uint32_t, const void *);
        CHECK(XSYM(fprov_t, giii_provide)("codec", 3, &codec) == GIII_OK);
    }
    return 0;
}

static const giii_native_app_t provider_app = {.on_event = provider_event};

static int32_t s_encoded;

static int32_t user_event(const giii_native_event_t *ev)
{
    if (ev->type == GIII_EVT_START || ev->type == GIII_EVT_INPUT) {
        typedef const void *(*fuse_t)(const char *, uint32_t);
        const codec_ops_t *c = XSYM(fuse_t, giii_use)("codec", 2);
        CHECK(c != NULL);
        CHECK(XSYM(fuse_t, giii_use)("codec", 9) == NULL); /* too old */
        s_encoded = c != NULL ? c->encode(21) : 0;
    }
    return 0;
}

static const giii_native_app_t user_app = {.on_event = user_event};

static void test_provider_is_not_unloaded_while_used(void)
{
    setup();
    uint32_t perms = GIII_PERM_NATIVE | GIII_PERM_EXPERIMENTAL_API;
    grant = perms;
    giii_owner_t prov = launch(0, "dev.giiicon.tests.provider", &provider_app, perms, NULL);
    giii_owner_t user = launch(1, "dev.giiicon.tests.user", &user_app, perms, NULL);
    CHECK(s_encoded == 42);
    /* stopping the provider stops its user first; the code goes when the user is gone */
    stop(prov);
    CHECK(state_of(user) == GIII_APP_STOPPED || state_of(user) == GIII_APP_FAILED);
    CHECK(h.unloads == 2);
    CHECK(!any_running());
}

int main(void)
{
    RUN(test_inspect_real_builds);
    RUN(test_symbol_list_matches_the_sdk);
    RUN(test_load_unload_leaves_nothing);
    RUN(test_native_trust_and_disabled_apps);
    RUN(test_failure_and_exit);
    RUN(test_tasks_must_stop_before_unload);
    RUN(test_provider_is_not_unloaded_while_used);
    teardown();
    free(s_elf);
    TEST_EXIT();
}
