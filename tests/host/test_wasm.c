#include "giii/bus.h"
#include "giii/gfx/font.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii/wasm/runtime.h"
#include "giii_test.h"

_Static_assert(sizeof(giii_sensor_sample_t) == 32, "sensor wire layout");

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

static giii_platform_fake_t fake;
static giii_platform_t plat;
static giii_supervisor_t sup;
static giii_app_instance_t apps[4];
static giii_wasm_runtime_t rt;
static uint16_t screen_px[320 * 240];
static giii_canvas_t screen;

static struct {
    int presents;
    char last_log[160];
    int logs;
    uint32_t pcm_frames;
    int pcm_open, pcm_close;
    int cam_open, cam_close;
    int mic_open, mic_close, sensor_open, sensor_close;
    int64_t now;
} h;

static giii_feature_status_t feature(void *ctx, giii_owner_t o, const char *name)
{
    (void)ctx;
    (void)o;
    return strcmp(name, "speaker") == 0 || strcmp(name, "camera") == 0 ? GIII_FEATURE_SUPPORTED
                                                                       : GIII_FEATURE_UNSUPPORTED;
}

static void hlog(void *ctx, giii_owner_t o, int level, const char *msg, size_t len)
{
    (void)ctx;
    (void)o;
    (void)level;
    h.logs++;
    size_t n = len < sizeof(h.last_log) - 1 ? len : sizeof(h.last_log) - 1;
    memcpy(h.last_log, msg, n);
    h.last_log[n] = '\0';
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

static giii_err_t pcm_open(void *ctx, giii_owner_t o, uint32_t rate, uint8_t ch, void **stream)
{
    (void)ctx;
    (void)o;
    (void)rate;
    (void)ch;
    h.pcm_open++;
    *stream = &h;
    return GIII_OK;
}

static giii_err_t pcm_write(void *ctx, void *stream, const int16_t *pcm, uint32_t frames,
                            uint32_t *accepted)
{
    (void)ctx;
    (void)stream;
    (void)pcm;
    h.pcm_frames += frames;
    *accepted = frames;
    return GIII_OK;
}

static void pcm_close(void *ctx, void *stream)
{
    (void)ctx;
    (void)stream;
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

static giii_err_t cam_copy(void *ctx, giii_owner_t o, uint16_t frame, const giii_img_rect_t *r,
                           uint8_t fmt, uint8_t *dst, size_t cap, size_t *len)
{
    (void)ctx;
    (void)o;
    (void)fmt;
    size_t n = (size_t)r->w * r->h;
    if (frame != 1 || n > cap) {
        return GIII_ERR_STALE_HANDLE;
    }
    memset(dst, 7, n);
    *len = n;
    return GIII_OK;
}

static giii_err_t cam_release(void *ctx, giii_owner_t o, uint16_t frame)
{
    (void)ctx;
    (void)o;
    (void)frame;
    return GIII_OK;
}

static void cam_close(void *ctx, giii_owner_t o)
{
    (void)ctx;
    (void)o;
    h.cam_close++;
}

static int64_t clock_us(void *ctx)
{
    (void)ctx;
    return h.now += 10;
}

static giii_err_t save_write(void *ctx, giii_owner_t o, const char *slot, const void *buf, size_t n)
{
    (void)ctx;
    (void)o;
    CHECK(strcmp(slot, "state") == 0 && n == 5 && memcmp(buf, "hello", 5) == 0);
    return GIII_OK;
}
static giii_err_t save_read(void *ctx, giii_owner_t o, const char *slot, void *buf, size_t cap,
                            size_t *n)
{
    (void)ctx;
    (void)o;
    (void)slot;
    if (cap < 5)
        return GIII_ERR_NO_SPACE;
    memcpy(buf, "hello", 5);
    *n = 5;
    return GIII_OK;
}
static giii_err_t sensor_open(void *ctx, giii_owner_t o, uint8_t kind, uint16_t hz, uint16_t *sub)
{
    (void)ctx;
    (void)o;
    CHECK(kind == 1 && hz == 30);
    h.sensor_open++;
    *sub = 7;
    return GIII_OK;
}
static giii_err_t sensor_read(void *ctx, giii_owner_t o, uint16_t sub, giii_sensor_sample_t *out)
{
    (void)ctx;
    (void)o;
    CHECK(sub == 7);
    *out = (giii_sensor_sample_t){.sensor = 1, .t_us = 1234, .v = {1, 2, 3, 4}};
    return GIII_OK;
}
static void sensor_close(void *ctx, giii_owner_t o, uint16_t sub)
{
    (void)ctx;
    (void)o;
    CHECK(sub == 7);
    h.sensor_close++;
}
static giii_err_t mic_open(void *ctx, giii_owner_t o, uint32_t rate, uint8_t mode, void **stream)
{
    (void)ctx;
    (void)o;
    CHECK(rate == 16000 && mode == 4);
    h.mic_open++;
    *stream = &h;
    return GIII_OK;
}
static giii_err_t mic_read(void *ctx, void *stream, int16_t *pcm, uint32_t max, uint32_t *got)
{
    (void)ctx;
    CHECK(stream == &h);
    for (uint32_t i = 0; i < max; i++)
        pcm[i] = (int16_t)i;
    *got = max;
    return GIII_OK;
}
static void mic_close(void *ctx, void *stream)
{
    (void)ctx;
    CHECK(stream == &h);
    h.mic_close++;
}

static giii_bus_t test_bus;
static giii_devreg_t test_devices;
static int usb_opens, usb_closes, usb_sends;
static giii_err_t test_i2c(void *ctx, uint8_t port, uint32_t hz, uint8_t addr, const uint8_t *w,
                           size_t wn, uint8_t *r, size_t rn, uint32_t timeout)
{
    (void)ctx;
    (void)port;
    (void)hz;
    (void)timeout;
    CHECK(addr == 0x23 && wn == 1 && w[0] == 1 && rn == 2);
    memset(r, 42, rn);
    return GIII_OK;
}
static void *bus(void *ctx)
{
    (void)ctx;
    return &test_bus;
}
static void *devices(void *ctx)
{
    (void)ctx;
    return &test_devices;
}
static const char *usb_mode(void *ctx)
{
    (void)ctx;
    return "controller";
}
static giii_err_t usb_lease(void *ctx, giii_owner_t owner, uint8_t kind, bool on)
{
    (void)ctx;
    (void)kind;
    if (on && !giii_sup_has_perm(&sup, owner, GIII_PERM_HID_OUTPUT))
        return GIII_ERR_DENIED;
    if (on)
        usb_opens++;
    else
        usb_closes++;
    return GIII_OK;
}
static giii_err_t usb_send(void *ctx, giii_owner_t owner, uint8_t what, const uint8_t *data,
                           size_t n)
{
    (void)ctx;
    (void)data;
    CHECK(giii_sup_has_perm(&sup, owner, GIII_PERM_HID_OUTPUT));
    CHECK((what == 1 && n == 7) || (what == 2 && n == 8) || (what == 3 && n == 4));
    usb_sends++;
    return GIII_OK;
}

static giii_wasm_host_t host = {.feature = feature,
                                .log = hlog,
                                .surface = surface,
                                .present = present,
                                .pcm_open = pcm_open,
                                .pcm_write = pcm_write,
                                .pcm_close = pcm_close,
                                .cam_open = cam_open,
                                .cam_copy = cam_copy,
                                .cam_release = cam_release,
                                .cam_close = cam_close,
                                .save_read = save_read,
                                .save_write = save_write,
                                .sensor_open = sensor_open,
                                .sensor_read = sensor_read,
                                .sensor_close = sensor_close,
                                .mic_open = mic_open,
                                .mic_read = mic_read,
                                .mic_close = mic_close,
                                .bus = bus,
                                .devices = devices,
                                .usb_mode = usb_mode,
                                .usb_lease = usb_lease,
                                .usb_send = usb_send};

static uint8_t *load(const char *name, size_t *len)
{
    char p[256];
    (void)snprintf(p, sizeof(p), "%s/wasm/%s", GIII_FIXTURES, name);
    uint8_t *b;
    long n = read_host_file(p, &b);
    CHECK(n > 0);
    *len = (size_t)n;
    return b;
}

static void setup(void)
{
    memset(&h, 0, sizeof(h));
    usb_opens = usb_closes = usb_sends = 0;
    uint8_t nports;
    const giii_bus_port_t *ports = giii_bus_ports_cores3(false, &nports);
    giii_bus_ops_t ops = {.i2c_xfer = test_i2c};
    giii_bus_init(&test_bus, &ops, ports, nports, 100);
    giii_devreg_init(&test_devices);
    CHECK(giii_devreg_add(&test_devices, GIII_DEVSRC_BUILTIN, "Light", "sensor.light", "lx",
                          0xffff) == 0);
    giii_platform_fake_init(&fake, &plat);
    giii_supervisor_config_t cfg = {.platform = &plat,
                                    .max_apps = 4,
                                    .mem_pool_bytes = 4u << 20,
                                    .stop_deadline_us = 1000000,
                                    .events_per_round = 8};
    CHECK(giii_sup_init(&sup, &cfg, apps) == GIII_OK);
    host.font = giii_font_builtin();
    giii_canvas_init(&screen, screen_px, 320, 240, 320);
    CHECK(giii_wasm_runtime_init(&rt, &sup, &host) == GIII_OK);
    rt.now_us = clock_us;
    CHECK(giii_sup_add_runtime(&sup, &rt.runtime) == GIII_OK);
}

static giii_owner_t launch(giii_app_desc_t *d, const char *file, uint32_t mem, size_t *len,
                           uint8_t **img)
{
    *img = load(file, len);
    *d = (giii_app_desc_t){.id = "dev.giiicon.tests.wasm",
                           .sdk_min = GIII_SDK_VERSION,
                           .runtime = "wasm",
                           .mem_request = mem,
                           .mem_min = mem,
                           .image = *img,
                           .image_size = *len};
    giii_owner_t id = GIII_OWNER_NONE;
    char why[160];
    giii_err_t err = giii_sup_launch(&sup, d, true, &id, why, sizeof(why));
    if (err != GIII_OK) {
        fprintf(stderr, "  launch %s: %s (%s)\n", file, giii_err_name(err), why);
    }
    for (int i = 0; i < 3; i++) {
        giii_sup_tick(&sup);
    }
    return id;
}

static void post(giii_owner_t id, uint32_t type, int32_t a, int32_t b)
{
    giii_event_t e = {.type = type, .a = a, .b = b};
    CHECK(giii_sup_post(&sup, id, &e) == GIII_OK);
    for (int i = 0; i < 3; i++) {
        giii_sup_tick(&sup);
    }
}

static uint8_t state_of(giii_owner_t id)
{
    return giii_sup_app(&sup, id)->state;
}

static void test_validation_before_start(void)
{
    setup();
    struct {
        const char *file;
        giii_err_t want;
        const char *why;
    } cases[] = {
        {"badimport.wasm", GIII_ERR_DENIED, "not part of ABI"},
        {"wasi.wasm", GIII_ERR_DENIED, "wasi_snapshot_preview1.fd_write"},
        {"badsig.wasm", GIII_ERR_INCOMPATIBLE, "signature"},
        {"noevent.wasm", GIII_ERR_INCOMPATIBLE, "giii_event"},
        {"memimport.wasm", GIII_ERR_DENIED, "only functions"},
        {"simd.wasm", GIII_ERR_CORRUPT, "not a valid module"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        size_t n;
        uint8_t *b = load(cases[i].file, &n);
        char why[160] = "";
        giii_err_t err = giii_wasm_check_module(&rt, b, n, why, sizeof(why));
        if (err != cases[i].want) {
            fprintf(stderr, "  %s: %s (%s)\n", cases[i].file, giii_err_name(err), why);
        }
        CHECK(err == cases[i].want);
        CHECK_CONTAINS(why, cases[i].why);
        free(b);
    }
    static uint8_t junk[64] = {0, 'a', 's', 'm', 1, 0, 0, 0, 0xFF};
    char why[160];
    CHECK(giii_wasm_check_module(&rt, junk, sizeof(junk), why, sizeof(why)) == GIII_ERR_CORRUPT);
    rt.max_module = 100;
    size_t n;
    uint8_t *b = load("puzzle.wasm", &n);
    CHECK(giii_wasm_check_module(&rt, b, n, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    rt.max_module = 2u << 20;
    CHECK(giii_wasm_check_module(&rt, b, n, why, sizeof(why)) == GIII_OK);
    free(b);
    /* a refused module never starts */
    giii_app_desc_t d;
    uint8_t *img;
    giii_owner_t id = launch(&d, "badimport.wasm", 256 * 1024, &n, &img);
    CHECK(id == GIII_OWNER_NONE || state_of(id) == GIII_APP_FAILED);
    free(img);
}

static void test_puzzle_draws_and_takes_input(void)
{
    setup();
    giii_app_desc_t d;
    size_t n;
    uint8_t *img;
    giii_owner_t id = launch(&d, "puzzle.wasm", 512 * 1024, &n, &img);
    CHECK(id != GIII_OWNER_NONE && state_of(id) == GIII_APP_FOREGROUND);
    CHECK(h.presents == 1);
    CHECK(screen_px[0] == giii_rgb(16, 24, 48)); /* the batch reached the surface */
    int before = h.presents;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            int x = 80 + c * 60, y = 40 + r * 60;
            post(id, GIII_EVT_INPUT, 3 | (1 << 8), x | (y << 16));
        }
    }
    CHECK(h.presents > before); /* at least one tile next to the hole moved */
    giii_wasm_stats_t st;
    CHECK(giii_wasm_stats(&rt, id, &st) == GIII_OK);
    CHECK(st.events >= 10 && st.host_calls >= 2 && st.mem_peak > 128 * 1024 && st.traps == 0);
    CHECK(giii_sup_stop(&sup, id, GIII_OK) == GIII_OK);
    for (int i = 0; i < 4; i++) {
        giii_sup_tick(&sup);
    }
    CHECK(state_of(id) == GIII_APP_STOPPED);
    giii_sup_diag_t diag;
    giii_sup_diag(&sup, &diag);
    CHECK(diag.mem_committed == 0 && diag.handles_used == 0);
    CHECK(rt.last_exit.mem_bytes == 0); /* every byte WAMR took for the app came back */
    free(img);
}

static void test_feature_fallback_and_audio(void)
{
    setup();
    giii_app_desc_t d;
    size_t n;
    uint8_t *img;
    giii_owner_t id = launch(&d, "beeper.wasm", 256 * 1024, &n, &img);
    CHECK(state_of(id) == GIII_APP_FOREGROUND);
    CHECK_CONTAINS(h.last_log, "tap to beep"); /* no IMU here: the touch fallback */
    CHECK(h.pcm_open == 1);
    post(id, GIII_EVT_INPUT, 3 | (1 << 8), 10 | (10 << 16));
    CHECK(h.pcm_frames == 256);
    CHECK(giii_sup_stop(&sup, id, GIII_OK) == GIII_OK);
    for (int i = 0; i < 4; i++) {
        giii_sup_tick(&sup);
    }
    CHECK(h.pcm_close == 1);
    free(img);
}

static void test_rust_sample_runs_the_same_way(void)
{
    setup();
    giii_app_desc_t d;
    size_t n;
    uint8_t *img;
    giii_owner_t id = launch(&d, "rust_beeper.wasm", 256 * 1024, &n, &img);
    CHECK(state_of(id) == GIII_APP_FOREGROUND);
    CHECK_CONTAINS(h.last_log, "rust: tap to beep");
    post(id, GIII_EVT_INPUT, 3 | (1 << 8), 10 | (10 << 16));
    CHECK(h.pcm_frames == 256 && h.presents == 1);
    CHECK(giii_sup_stop(&sup, id, GIII_OK) == GIII_OK);
    for (int i = 0; i < 4; i++) {
        giii_sup_tick(&sup);
    }
    CHECK(h.pcm_close == 1 && state_of(id) == GIII_APP_STOPPED);
    free(img);
}

static giii_owner_t hostile(uint8_t **img)
{
    static giii_app_desc_t descs[8]; /* must outlive the app */
    static unsigned next;
    giii_app_desc_t *d = &descs[next++ % 8];
    size_t n;
    giii_owner_t id = launch(d, "hostile.wasm", 512 * 1024, &n, img);
    CHECK(state_of(id) == GIII_APP_FOREGROUND);
    return id;
}

static void test_hostile_app_cannot_cross_into_the_host(void)
{
    setup();
    uint8_t *img;
    giii_owner_t id = hostile(&img);
    post(id, 128, 6, 0);
    CHECK_CONTAINS(h.last_log, "handles ok");
    post(id, 128, 7, 0);
    CHECK_CONTAINS(h.last_log, "sizes ok");
    post(id, 128, 3, 0);
    CHECK_CONTAINS(h.last_log, "grow refused");
    post(id, 128, 9, 0);
    CHECK_CONTAINS(h.last_log, "budget ok");
    CHECK(state_of(id) == GIII_APP_FOREGROUND); /* refusals are not faults */

    /* An out-of-bounds pointer traps the app; the host never reads outside its memory. */
    post(id, 128, 4, 0);
    CHECK(state_of(id) == GIII_APP_FAILED);
    CHECK_CONTAINS(rt.last_exit.last_trap, "out of bounds");
    free(img);
    id = hostile(&img);
    post(id, 128, 5, 0); /* length that runs off the end of memory */
    CHECK(state_of(id) == GIII_APP_FAILED);
    CHECK_CONTAINS(rt.last_exit.last_trap, "out of bounds");
    free(img);
    giii_sup_diag_t diag;
    giii_sup_diag(&sup, &diag);
    CHECK(diag.mem_committed == 0);
}

static void test_runaway_code_is_stopped(void)
{
    setup();
    uint8_t *img;
    giii_owner_t id = hostile(&img);
    rt.fuel_per_event = 2000000;
    post(id, 128, 1, 0); /* for (;;) */
    CHECK(state_of(id) == GIII_APP_FAILED);
    CHECK(giii_sup_app(&sup, id)->exit_reason == GIII_ERR_TIMEOUT);
    CHECK_CONTAINS(rt.last_exit.last_trap, "instruction limit");
    giii_sup_diag_t diag;
    giii_sup_diag(&sup, &diag);
    CHECK(diag.foreground == GIII_OWNER_NONE); /* back to the shell (none in this test) */
    free(img);

    id = hostile(&img);
    post(id, 128, 2, 0); /* unbounded recursion */
    CHECK(state_of(id) == GIII_APP_FAILED);
    CHECK_CONTAINS(rt.last_exit.last_trap, "stack overflow");
    CHECK(rt.last_exit.stack[0] != '\0'); /* the trap carries a call stack */
    free(img);

    id = hostile(&img);
    post(id, 128, 8, 0); /* giii.exit(3) */
    CHECK(state_of(id) == GIII_APP_STOPPED);
    CHECK(giii_sup_app(&sup, id)->exit_reason == GIII_ERR_IO);
    free(img);
    giii_sup_diag(&sup, &diag);
    CHECK(diag.mem_committed == 0 && diag.handles_used == 0);
}

static void test_leases_come_back(void)
{
    setup();
    giii_app_desc_t d;
    size_t n;
    uint8_t *img;
    giii_owner_t id = launch(&d, "cam.wasm", 256 * 1024, &n, &img);
    CHECK_CONTAINS(h.last_log, "frame ok");
    CHECK(h.cam_open == 1 && h.cam_close == 0);
    post(id, 128, 0, 0); /* the app reports a fatal error and is failed */
    CHECK(state_of(id) == GIII_APP_FAILED);
    CHECK(h.cam_close == 1); /* the camera it left open was closed */
    free(img);
    giii_sup_diag_t diag;
    giii_sup_diag(&sup, &diag);
    CHECK(diag.mem_committed == 0);
}

static void test_boot_selftest_module_fits_small_budgets(void)
{
    setup();
    giii_app_desc_t d;
    size_t n;
    uint8_t *img;
    giii_owner_t id = launch(&d, "selftest.wasm", 88 * 1024, &n, &img); /* as on the device */
    CHECK(state_of(id) == GIII_APP_FOREGROUND);
    giii_wasm_stats_t st;
    CHECK(giii_wasm_stats(&rt, id, &st) == GIII_OK);
    fprintf(stderr, "  selftest peak %u bytes\n", (unsigned)st.mem_peak);
    CHECK(st.mem_peak < 88 * 1024);
    post(id, 128, 0, 0);
    CHECK(state_of(id) == GIII_APP_FAILED &&
          giii_sup_app(&sup, id)->exit_reason == GIII_ERR_TIMEOUT);
    free(img);
}

static void test_additive_services(void)
{
    for (int mode = 0; mode <= 4; mode++) {
        setup();
        giii_app_desc_t d;
        size_t n;
        uint8_t *img;
        giii_owner_t id = launch(&d, "services.wasm", 512 * 1024, &n, &img);
        CHECK_CONTAINS(h.last_log, "services ok");
        CHECK(h.mic_open == 1 && h.sensor_open == 1);
        post(id, 128, mode, 0);
        if (mode == 4) {
            CHECK_CONTAINS(h.last_log, "stale ok");
            post(id, 128, 0, 0);
        }
        CHECK(state_of(id) == GIII_APP_FAILED);
        if (mode >= 1 && mode <= 3)
            CHECK_CONTAINS(rt.last_exit.last_trap, "out of bounds");
        CHECK(h.mic_close == 1 && h.sensor_close == 1);
        CHECK(rt.last_exit.mem_bytes == 0);
        free(img);
    }
}

static void test_bus_usb_services(void)
{
    for (int mode = 0; mode <= 3; mode++) {
        setup();
        giii_app_desc_t d;
        size_t n;
        uint8_t *img;
        giii_owner_t id = launch(&d, "bus_usb.wasm", 512 * 1024, &n, &img);
        CHECK(state_of(id) == GIII_APP_FOREGROUND);
        CHECK_CONTAINS(h.last_log, "bus permission ok");
        CHECK(giii_sup_grant(&sup, id, GIII_PERM_EXTERNAL_BUS | GIII_PERM_HID_OUTPUT) == GIII_OK);
        post(id, 128, mode <= 1 ? 0 : mode - 1, 0);
        if (mode >= 2) {
            CHECK(state_of(id) == GIII_APP_FAILED);
            CHECK_CONTAINS(rt.last_exit.last_trap, "out of bounds");
        } else {
            CHECK(state_of(id) == GIII_APP_FOREGROUND);
            CHECK_CONTAINS(h.last_log, "bus usb ok");
            CHECK(usb_opens == 1 && usb_sends == 3);
            CHECK(test_bus.l[0].used);
            if (mode == 1) {
                post(id, 129, 0, 0);
                CHECK_CONTAINS(h.last_log, "stale bus ok");
                CHECK(!test_bus.l[0].used);
            }
            CHECK(giii_sup_stop(&sup, id, GIII_OK) == GIII_OK);
            for (int i = 0; i < 4; i++)
                giii_sup_tick(&sup);
        }
        CHECK(!test_bus.l[0].used);
        CHECK(usb_closes >= 1);
        CHECK(rt.last_exit.mem_bytes == 0);
        free(img);
    }
}

int main(void)
{
    RUN(test_bus_usb_services);
    RUN(test_additive_services);
    RUN(test_validation_before_start);
    RUN(test_puzzle_draws_and_takes_input);
    RUN(test_feature_fallback_and_audio);
    RUN(test_rust_sample_runs_the_same_way);
    RUN(test_hostile_app_cannot_cross_into_the_host);
    RUN(test_runaway_code_is_stopped);
    RUN(test_leases_come_back);
    RUN(test_boot_selftest_module_fits_small_budgets);
    TEST_EXIT();
}
