#include "giii/gfx/font.h"
#include "giii/input/input.h"
#include "giii/lua/runtime.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii/storage/fs.h"
#include "giii_test.h"

static giii_platform_fake_t fake;
static giii_platform_t plat;
static giii_supervisor_t sup;
static giii_app_instance_t apps[4];
static giii_lua_runtime_t rt;
static uint16_t screen_px[320 * 240];
static giii_canvas_t screen;

static struct {
    int presents;
    char last_log[200];
    char logs_text[2048];
    int logs;
    uint32_t pcm_frames;
    int pcm_open, pcm_close;
    int cam_open, cam_close;
    int sensor_open, sensor_close;
    int mic_open, mic_close;
    int64_t now;
    struct {
        giii_owner_t owner;
        char slot[32];
        char data[64];
        size_t len;
    } saves[8];
} h;

static giii_feature_status_t feature(void *ctx, giii_owner_t o, const char *name)
{
    (void)ctx;
    (void)o;
    return strcmp(name, "speaker") == 0 ? GIII_FEATURE_SUPPORTED : GIII_FEATURE_UNSUPPORTED;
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
    size_t used = strlen(h.logs_text);
    (void)snprintf(h.logs_text + used, sizeof(h.logs_text) - used, "%s\n", h.last_log);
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

static giii_err_t save_read(void *ctx, giii_owner_t o, const char *slot, void *buf, size_t cap,
                            size_t *len)
{
    (void)ctx;
    for (int i = 0; i < 8; i++) {
        if (h.saves[i].owner == o && strcmp(h.saves[i].slot, slot) == 0) {
            if (h.saves[i].len > cap) {
                return GIII_ERR_OVERFLOW;
            }
            memcpy(buf, h.saves[i].data, h.saves[i].len);
            *len = h.saves[i].len;
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

static giii_err_t save_write(void *ctx, giii_owner_t o, const char *slot, const void *buf,
                             size_t len)
{
    (void)ctx;
    for (int i = 0; i < 8; i++) {
        if (h.saves[i].owner == 0 ||
            (h.saves[i].owner == o && strcmp(h.saves[i].slot, slot) == 0)) {
            if (len > sizeof(h.saves[i].data) || strlen(slot) >= sizeof(h.saves[i].slot)) {
                return GIII_ERR_NO_SPACE;
            }
            h.saves[i].owner = o;
            (void)snprintf(h.saves[i].slot, sizeof(h.saves[i].slot), "%s", slot);
            memcpy(h.saves[i].data, buf, len);
            h.saves[i].len = len;
            return GIII_OK;
        }
    }
    return GIII_ERR_NO_SPACE;
}

static giii_err_t sensor_open(void *ctx, giii_owner_t o, uint8_t sensor, uint16_t hz, uint16_t *sub)
{
    (void)ctx;
    (void)o;
    (void)hz;
    h.sensor_open++;
    *sub = sensor;
    return sensor == GIII_SENSOR_ACCEL ? GIII_OK : GIII_ERR_UNSUPPORTED;
}

static giii_err_t sensor_read(void *ctx, giii_owner_t o, uint16_t sub, giii_sensor_sample_t *out)
{
    (void)ctx;
    (void)o;
    out->sensor = (uint8_t)sub;
    out->v[0] = 0.5f;
    out->v[2] = -9.8f;
    out->t_us = 1234;
    return GIII_OK;
}

static void sensor_close(void *ctx, giii_owner_t o, uint16_t sub)
{
    (void)ctx;
    (void)o;
    (void)sub;
    h.sensor_close++;
}

static giii_err_t mic_open(void *ctx, giii_owner_t o, uint32_t rate, uint8_t mode, void **stream)
{
    (void)ctx;
    (void)o;
    (void)rate;
    (void)mode;
    h.mic_open++;
    *stream = &h;
    return GIII_OK;
}

static giii_err_t mic_read(void *ctx, void *stream, int16_t *pcm, uint32_t max, uint32_t *got)
{
    (void)ctx;
    (void)stream;
    uint32_t n = max < 100 ? max : 100; /* 100 samples are waiting */
    for (uint32_t i = 0; i < n; i++) {
        pcm[i] = (int16_t)i;
    }
    *got = n;
    return GIII_OK;
}

static void mic_close(void *ctx, void *stream)
{
    (void)ctx;
    (void)stream;
    h.mic_close++;
}

static giii_wasm_host_t apphost = {.feature = feature,
                                   .log = hlog,
                                   .surface = surface,
                                   .present = present,
                                   .pcm_open = pcm_open,
                                   .pcm_write = pcm_write,
                                   .pcm_close = pcm_close,
                                   .cam_open = cam_open,
                                   .cam_copy = cam_copy,
                                   .cam_release = cam_release,
                                   .cam_close = cam_close};

/* giii.usb (#21): records what the app sent */
static struct {
    int leases, closes, sends;
    uint8_t what, data[8];
    size_t len;
} u;

static giii_err_t usb_lease(void *ctx, giii_owner_t o, uint8_t kind, bool on)
{
    (void)ctx;
    (void)o;
    if (!on) {
        u.closes++;
        return GIII_OK;
    }
    u.leases++;
    return kind == 1 ? GIII_OK : GIII_ERR_STATE; /* the device is in controller mode */
}

static giii_err_t usb_send(void *ctx, giii_owner_t o, uint8_t what, const uint8_t *data, size_t len)
{
    (void)ctx;
    (void)o;
    u.sends++;
    u.what = what;
    u.len = len < sizeof(u.data) ? len : sizeof(u.data);
    memcpy(u.data, data, u.len);
    return GIII_OK;
}

static const char *usb_mode(void *ctx)
{
    (void)ctx;
    return "controller";
}

/* giii.bus (#26): a broker over a fake Port A with a light sensor at 0x23 */
#include "giii/bus.h"
#include "giii/hal/i2c.h"

static giii_i2c_fake_t s_i2c;
static giii_i2c_bus_t s_i2c_bus;
static giii_bus_t s_bus;
static giii_devreg_t s_devs;
static bool s_bus_on;

static giii_err_t fbus_xfer(void *ctx, uint8_t port, uint32_t hz, uint8_t addr, const uint8_t *w,
                            size_t wn, uint8_t *r, size_t rn, uint32_t timeout_ms)
{
    (void)ctx;
    (void)port;
    (void)hz;
    return s_i2c_bus.xfer(s_i2c_bus.ctx, addr, w, wn, r, rn, timeout_ms);
}

static void *host_bus(void *ctx)
{
    (void)ctx;
    return s_bus_on ? &s_bus : NULL;
}

static void *host_devices(void *ctx)
{
    (void)ctx;
    return s_bus_on ? &s_devs : NULL;
}

static giii_lua_host_t host = {.app = &apphost,
                               .bus = host_bus,
                               .devices = host_devices,
                               .usb_lease = usb_lease,
                               .usb_send = usb_send,
                               .usb_mode = usb_mode,
                               .save_read = save_read,
                               .save_write = save_write,
                               .sensor_open = sensor_open,
                               .sensor_read = sensor_read,
                               .sensor_close = sensor_close,
                               .mic_open = mic_open,
                               .mic_read = mic_read,
                               .mic_close = mic_close};

/* Stops whatever the previous test left running, so its state is freed. */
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
        h.now += 2000000; /* past the stop deadline */
        giii_sup_tick(&sup);
    }
}

static void setup(void)
{
    teardown();
    memset(&h, 0, sizeof(h));
    giii_platform_fake_init(&fake, &plat);
    giii_supervisor_config_t cfg = {.platform = &plat,
                                    .max_apps = 4,
                                    .mem_pool_bytes = 8u << 20,
                                    .stop_deadline_us = 1000000,
                                    .events_per_round = 8};
    CHECK(giii_sup_init(&sup, &cfg, apps) == GIII_OK);
    apphost.font = giii_font_builtin();
    giii_canvas_init(&screen, screen_px, 320, 240, 320);
    CHECK(giii_lua_runtime_init(&rt, &sup, &host) == GIII_OK);
    rt.now_us = clock_us;
    CHECK(giii_sup_add_runtime(&sup, &rt.runtime) == GIII_OK);
}

/* A bundle from (name, source) pairs, NULL-terminated. */
static uint8_t s_bundles[4][16384];
static size_t s_bundle_len[4];

static const uint8_t *bundle(int slot, const char *const *files)
{
    size_t off;
    CHECK(giii_lua_bundle_begin(s_bundles[slot], sizeof(s_bundles[slot]), &off));
    for (int i = 0; files[i] != NULL; i += 2) {
        CHECK(giii_lua_bundle_add(s_bundles[slot], sizeof(s_bundles[slot]), &off, files[i],
                                  files[i + 1], strlen(files[i + 1])));
    }
    s_bundle_len[slot] = off;
    return s_bundles[slot];
}

static giii_app_desc_t s_desc[4];

static giii_owner_t launch_bundle(int slot, uint32_t mem)
{
    s_desc[slot] =
        (giii_app_desc_t){.id = slot == 1 ? "dev.giiicon.tests.lua.b" : "dev.giiicon.tests.lua",
                          .sdk_min = GIII_SDK_VERSION,
                          .runtime = "lua",
                          .entry = "main.lua",
                          .mem_request = mem,
                          .mem_min = mem,
                          .image = s_bundles[slot],
                          .image_size = s_bundle_len[slot]};
    giii_owner_t id = GIII_OWNER_NONE;
    char why[200];
    giii_err_t err = giii_sup_launch(&sup, &s_desc[slot], true, &id, why, sizeof(why));
    if (err != GIII_OK) {
        fprintf(stderr, "  launch: %s (%s)\n", giii_err_name(err), why);
    }
    for (int i = 0; i < 3; i++) {
        giii_sup_tick(&sup);
    }
    return id;
}

static giii_owner_t run_main(const char *src, uint32_t mem)
{
    const char *files[] = {"main.lua", src, NULL};
    bundle(0, files);
    return launch_bundle(0, mem);
}

static void post(giii_owner_t id, uint16_t type, int32_t a, int32_t b)
{
    giii_event_t e = {.type = type, .a = a, .b = b, .t_us = h.now};
    CHECK(giii_sup_post(&sup, id, &e) == GIII_OK);
    for (int i = 0; i < 3; i++) {
        giii_sup_tick(&sup);
    }
}

static uint8_t state_of(giii_owner_t id)
{
    return giii_sup_app(&sup, id)->state;
}

static bool alive(giii_owner_t id)
{
    uint8_t s = state_of(id);
    return s == GIII_APP_FOREGROUND || s == GIII_APP_BACKGROUND;
}

/* --- tests ------------------------------------------------------------------------------------ */

static void test_bundle_checks(void)
{
    setup();
    char why[200];
    uint8_t junk[16] = "NOPE";
    CHECK(giii_lua_check_bundle(&rt, junk, sizeof(junk), "main.lua", why, sizeof(why)) ==
          GIII_ERR_CORRUPT);
    CHECK_CONTAINS(why, "GLB1");

    uint8_t b[256];
    size_t off;
    CHECK(giii_lua_bundle_begin(b, sizeof(b), &off));
    /* names the writer refuses: escaping, absolute, upper case, not Lua */
    const char *bad[] = {"../x.lua",  "/abs.lua",   "A.lua", "x.txt", "a//b.lua",
                         "a/./b.lua", "dep:/x.lua", "dep:x", ".lua"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(!giii_lua_bundle_add(b, sizeof(b), &off, bad[i], "x", 1));
    }

    const char *syntax[] = {"main.lua", "require('util')", "util.lua", "local x = = 1", NULL};
    const uint8_t *img = bundle(0, syntax);
    CHECK(giii_lua_check_bundle(&rt, img, s_bundle_len[0], "main.lua", why, sizeof(why)) ==
          GIII_ERR_CORRUPT);
    CHECK_CONTAINS(why, "util.lua:1:");

    const char *binary[] = {"main.lua", "\x1bLua\x54\x00 fake bytecode", NULL};
    img = bundle(0, binary);
    CHECK(giii_lua_check_bundle(&rt, img, s_bundle_len[0], "main.lua", why, sizeof(why)) ==
          GIII_ERR_CORRUPT);
    CHECK_CONTAINS(why, "binary chunk");

    const char *noentry[] = {"other.lua", "x = 1", NULL};
    img = bundle(0, noentry);
    CHECK(giii_lua_check_bundle(&rt, img, s_bundle_len[0], "main.lua", why, sizeof(why)) ==
          GIII_ERR_NOT_FOUND);

    /* a bundle with a lying length is refused before anything compiles */
    const char *ok[] = {"main.lua", "x = 1", NULL};
    img = bundle(0, ok);
    s_bundles[0][16] = 0xFF;
    CHECK(giii_lua_check_bundle(&rt, img, s_bundle_len[0], "main.lua", why, sizeof(why)) ==
          GIII_ERR_CORRUPT);
    rt.max_bundle = 4;
    CHECK(giii_lua_check_bundle(&rt, img, s_bundle_len[0], "main.lua", why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG);
    rt.max_bundle = 1u << 20;

    /* source nested deeper than LUAI_MAXCCALLS (40) is refused before it runs */
    static char deep[1200];
    size_t n = 0;
    n += (size_t)snprintf(deep + n, sizeof(deep) - n, "x = ");
    for (int i = 0; i < 300; i++) {
        deep[n++] = '(';
    }
    deep[n++] = '1';
    for (int i = 0; i < 300; i++) {
        deep[n++] = ')';
    }
    deep[n] = '\0';
    const char *nested[] = {"main.lua", deep, NULL};
    img = bundle(0, nested);
    CHECK(giii_lua_check_bundle(&rt, img, s_bundle_len[0], "main.lua", why, sizeof(why)) ==
          GIII_ERR_CORRUPT);
    CHECK_CONTAINS(why, "stack overflow");
}

static void test_hello_draws_requires_and_takes_input(void)
{
    setup();
    const char *files[] = {"main.lua",
                           "local util = require('lib.util')\n"
                           "local ui = require('giii.ui')\n"
                           "local gfx = giii.gfx\n"
                           "local taps = 0\n"
                           "local btn = ui.button(10, 100, 120, 40, 'Tap')\n"
                           "local function draw()\n"
                           "  gfx.clear(util.red)\n"
                           "  gfx.fill(0, 0, 20, 20, gfx.rgb(0, 255, 0))\n"
                           "  btn:draw(false)\n"
                           "  gfx.text(10, 60, 'taps ' .. taps, 0xFFFF)\n"
                           "  assert(gfx.present() >= 4)\n"
                           "end\n"
                           "giii.on('input', function(ev)\n"
                           "  if ev.kind == 'pointer' and ev.phase == 'up' and btn:hit(ev) then\n"
                           "    taps = taps + 1\n"
                           "    print('tap', taps, ev.x, ev.y)\n"
                           "    draw()\n"
                           "  end\n"
                           "end)\n"
                           "local w, h = gfx.size()\n"
                           "assert(w == 320 and h == 240 and giii.abi_version() == 1)\n"
                           "assert(giii.feature('speaker') == 0 and giii.feature('lidar') == 2)\n"
                           "draw()\n",
                           "lib/util.lua", "return {red = giii.gfx.rgb(255, 0, 0)}\n", NULL};
    bundle(0, files);
    giii_owner_t id = launch_bundle(0, 512 * 1024);
    CHECK(alive(id));
    CHECK(h.presents >= 1);
    CHECK(screen_px[5 + 5 * 320] == giii_rgb(0, 255, 0));
    CHECK(screen_px[300 + 200 * 320] == giii_rgb(255, 0, 0));
    int before = h.presents;
    /* pointer up at (20, 110): kind 2 | phase 3 << 8 */
    post(id, GIII_EVT_INPUT, 2 | (3 << 8), 20 | (110 << 16));
    CHECK(h.presents == before + 1);
    CHECK_CONTAINS(h.last_log, "tap\t1\t20\t110");
    post(id, GIII_EVT_INPUT, 2 | (3 << 8), 300 | (10 << 16)); /* outside the button */
    CHECK(h.presents == before + 1);
    giii_lua_stats_t st;
    CHECK(giii_lua_stats(&rt, id, &st) == GIII_OK);
    CHECK(st.events >= 3 && st.mem_bytes > 0 && st.host_calls > 0);
}

static void test_sandbox_has_no_way_out(void)
{
    setup();
    const char *files[] = {
        "main.lua",
        "assert(io == nil and os == nil and debug == nil and package == nil)\n"
        "assert(dofile == nil and loadfile == nil and string.dump == nil)\n"
        "assert(collectgarbage('count') > 0)\n"
        /* load: text only, whatever mode is asked for */
        "local f, err = load('\\27Lua\\84\\0', 'x', 'b')\n"
        "assert(f == nil and err:find('binary chunk'), err)\n"
        "assert(load('return 1 + 1')() == 2)\n"
        "local env = {}\n"
        "load('y = 5', 'c', 't', env)()\n"
        "assert(env.y == 5 and y == nil)\n"
        /* require: only this bundle, no paths, cycles reported */
        "for _, bad in ipairs({'../x', '/etc/passwd', 'a..b', 'os', 'x/y', 'A'}) do\n"
        "  local ok, e = pcall(require, bad)\n"
        "  assert(not ok, bad)\n"
        "end\n"
        "local ok, e = pcall(require, 'cyc_a')\n"
        "assert(not ok and e:find('module cycle'), e)\n"
        "assert(require('dev.example.lib:helper').name == 'helper')\n"
        "assert(require('dev.example.lib:helper') == require('dev.example.lib:helper'))\n"
        "local ok2, e2 = pcall(require, 'dev.other:helper')\n"
        "assert(not ok2 and e2:find('not found'), e2)\n"
        "print('sandbox ok')\n",
        "cyc_a.lua",
        "return require('cyc_b')\n",
        "cyc_b.lua",
        "return require('cyc_a')\n",
        "dep:dev.example.lib/helper.lua",
        "return {name = 'helper'}\n",
        NULL};
    bundle(0, files);
    giii_owner_t id = launch_bundle(0, 512 * 1024);
    CHECK(alive(id));
    CHECK_CONTAINS(h.logs_text, "sandbox ok");

    /* C recursion stops at LUAI_MAXCCALLS with an error the app can catch */
    setup();
    id = run_main("local function nest(n) if n > 0 then local ok, e = pcall(nest, n - 1)\n"
                  "  if not ok then error(e, 0) end end end\n"
                  "local ok, e = pcall(nest, 200)\n"
                  "assert(not ok and e:find('stack overflow'), e)\n"
                  "assert(pcall(nest, 20))\n"
                  "print('c levels ok')\n",
                  256 * 1024);
    CHECK(alive(id));
    CHECK_CONTAINS(h.logs_text, "c levels ok");
}

/* Every runaway is stopped and the OS keeps going: a fresh app runs right after. */
static void test_runaway_code_is_stopped(void)
{
    struct {
        const char *name;
        const char *src;
        giii_err_t want;
        const char *msg;
    } cases[] = {
        {"loop", "while true do end", GIII_ERR_TIMEOUT, "instruction budget"},
        {"loop in pcall", "while true do pcall(function() while true do end end) end",
         GIII_ERR_TIMEOUT, "instruction budget"},
        {"loop in coroutine",
         "local co = coroutine.wrap(function() while true do pcall(function() while true do end "
         "end) end end)\nco()",
         GIII_ERR_TIMEOUT, "instruction budget"},
        {"xpcall handler loop",
         "while true do xpcall(function() error('x') end, function() while true do end end) end",
         GIII_ERR_TIMEOUT, ""},
        /* the Lua stack lives in the app's memory: deep recursion meets the budget first */
        {"recursion", "local function f(n) return f(n + 1) + 1 end\nf(1)", GIII_ERR_NO_MEM,
         "not enough memory"},
        {"recursion through pcall", "local function f() pcall(f) f() end\nf()", GIII_ERR_TIMEOUT,
         ""},
        {"memory", "local t = {}\nwhile true do t[#t + 1] = string.rep('x', 1000) .. #t end",
         GIII_ERR_NO_MEM, "not enough memory"},
        {"memory in pcall",
         "while true do pcall(function() local t = {} for i = 1, 1e9 do t[i] = i end end) end",
         GIII_ERR_TIMEOUT, ""},
        {"backtracking pattern", "string.find(string.rep('a', 20000), '.-.-.-.-.-.-.-b')",
         GIII_ERR_CORRUPT, "pattern too complex"},
        {"plain find", "string.find(string.rep('a', 20000), string.rep('a', 2000) .. 'b', 1, true)",
         GIII_ERR_CORRUPT, "pattern too complex"},
        {"gsub backtracking", "string.gsub(string.rep('a', 5000), '(a*)*b', 'x')", GIII_ERR_CORRUPT,
         ""},
        {"huge string", "local s = string.rep('x', 1 << 30)", GIII_ERR_NO_MEM, ""},
        {"huge concat", "local s = 'x'\nfor i = 1, 64 do s = s .. s end", GIII_ERR_NO_MEM, ""},
        {"sort with endless comparator",
         "local t = {} for i = 1, 100 do t[i] = i end\n"
         "table.sort(t, function(a, b) while true do end end)",
         GIII_ERR_TIMEOUT, ""},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        setup();
        rt.steps_per_event = 2000000;
        giii_owner_t id = run_main(cases[i].src, 256 * 1024);
        uint8_t s = state_of(id);
        if (s != GIII_APP_FAILED) {
            fprintf(stderr, "  %s: state %u\n", cases[i].name, s);
        }
        CHECK(s == GIII_APP_FAILED);
        giii_app_instance_t *inst = giii_sup_app(&sup, id);
        if (inst->exit_reason != cases[i].want) {
            fprintf(stderr, "  %s: %s (%s)\n", cases[i].name, giii_err_name(inst->exit_reason),
                    rt.last_exit.last_error);
        }
        CHECK(inst->exit_reason == cases[i].want);
        CHECK_CONTAINS(rt.last_exit.last_error, cases[i].msg);
        CHECK(sup.mem_committed == 0); /* everything came back */
        giii_owner_t next = run_main("print('next app runs')", 128 * 1024);
        CHECK(alive(next));
    }
}

/* Lua runs finalizers, and some error paths, with its hooks off: the sandbox closes them. */
static void test_unhookable_paths_are_closed(void)
{
    setup();
    giii_owner_t id = run_main(
        "local ok, e = pcall(setmetatable, {}, {__gc = function() while true do end end})\n"
        "assert(not ok and e:find('__gc'), e)\n"
        "assert(getmetatable(setmetatable({}, {__index = {}})) ~= nil)\n"
        "collectgarbage()\n"
        "local ok2, v = xpcall(function() error('boom') end, function(m) return 'handled ' .. m "
        "end)\n"
        "assert(not ok2 and v:find('handled .*boom'), v)\n"
        "assert(select('#', xpcall(function(...) return ... end, print, 1, 2, 3)) == 4)\n"
        "local gen = coroutine.wrap(function() for i = 1, 3 do coroutine.yield(i) end end)\n"
        "assert(gen() == 1 and gen() == 2 and gen() == 3)\n"
        "print('closed paths ok')\n",
        128 * 1024);
    CHECK(alive(id));
    CHECK_CONTAINS(h.logs_text, "closed paths ok");
    /* a coroutine with a never-ending __close, killed by the budget, is not closed afterwards */
    setup();
    rt.steps_per_event = 200000;
    id = run_main(
        "local f = coroutine.wrap(function()\n"
        "  local x <close> = setmetatable({}, {__close = function() while true do end end})\n"
        "  while true do end\n"
        "end)\n"
        "f()\n",
        128 * 1024);
    CHECK(state_of(id) == GIII_APP_FAILED);
    CHECK(giii_sup_app(&sup, id)->exit_reason == GIII_ERR_TIMEOUT);
}

static void test_exit_cannot_be_caught(void)
{
    setup();
    giii_owner_t id = run_main("pcall(giii.exit, 0)\nwhile true do end", 128 * 1024);
    for (int i = 0; i < 5; i++) {
        giii_sup_tick(&sup);
    }
    CHECK(state_of(id) == GIII_APP_STOPPED);
    CHECK(giii_sup_app(&sup, id)->exit_reason == GIII_OK);
}

/* App A cannot reach B's state, files or handles: separate states, owner-scoped calls. */
static void test_apps_are_isolated(void)
{
    setup();
    const char *a_files[] = {"main.lua",
                             "secret = 'A only'\n"
                             "assert(giii.storage.save('slot', 'A data'))\n"
                             "sprite = giii.gfx.sprite(1, 1, '\\0\\0')\n"
                             "print('A sprite', sprite)\n",
                             "private.lua", "return 'A module'", NULL};
    bundle(0, a_files);
    giii_owner_t a = launch_bundle(0, 256 * 1024);
    CHECK(alive(a));
    const char *b_files[] = {"main.lua",
                             "assert(secret == nil)\n"
                             "local v, e = giii.storage.load('slot')\n"
                             "assert(v == nil and e == 'GIII_ERR_NOT_FOUND', tostring(e))\n"
                             "assert(not pcall(require, 'private'))\n"
                             /* A's handle values mean nothing here */
                             "for h = 1, 0x10000, 0x101 do\n"
                             "  local ok, err = giii.gfx.blit(h, 0, 0)\n"
                             "  assert(ok == nil and err:find('GIII_ERR'), tostring(err))\n"
                             "end\n"
                             "assert(giii.storage.save('slot', 'B data'))\n"
                             "assert(giii.storage.load('slot') == 'B data')\n"
                             "print('B isolated')\n",
                             NULL};
    bundle(1, b_files);
    giii_owner_t b = launch_bundle(1, 256 * 1024);
    CHECK(alive(b));
    CHECK_CONTAINS(h.logs_text, "B isolated");
    char data[16];
    size_t n = 0;
    CHECK(save_read(NULL, a, "slot", data, sizeof(data), &n) == GIII_OK && n == 6 &&
          memcmp(data, "A data", 6) == 0);
}

static void test_bindings_return_values_and_errors(void)
{
    setup();
    giii_owner_t id =
        run_main("local a = giii.audio.open(16000, 1)\n"
                 "assert(giii.audio.tone(a, 440, 100, 0.5) == 1600)\n"
                 "assert(giii.audio.write(a, string.rep('\\1\\0', 300) .. '\\9') == 300)\n"
                 "local x, name, code = giii.audio.open(16000, 1)\n"
                 "assert(x == nil and name == 'GIII_ERR_INVALID_ARG' and code < 0)\n"
                 "assert(giii.audio.close(a))\n"
                 "local _, closed = giii.audio.close(a)\n"
                 "assert(closed ~= nil)\n"
                 "local m = giii.audio.mic_open(16000)\n"
                 "assert(#giii.audio.mic_read(m, 1000) == 200)\n"
                 "local c = giii.camera.open(160, 120, giii.camera.GRAY8, 10)\n"
                 "assert(#giii.camera.copy(c, 1, 0, 0, 16, 8, giii.camera.GRAY8) == 128)\n"
                 "assert(select(2, giii.camera.open(160, 120)) == 'GIII_ERR_BUSY')\n"
                 "local s = giii.sensors.open('accel', 50)\n"
                 "local v = giii.sensors.read(s)\n"
                 "assert(v.x == 0.5 and v.t_us == 1234)\n"
                 "assert(select(2, giii.sensors.open('gyro')) == 'GIII_ERR_UNSUPPORTED')\n"
                 "assert(not pcall(giii.sensors.open, 'nose'))\n"
                 "assert(not pcall(giii.gfx.fill, 0, 0, 1e9, 1, 0))\n"
                 "assert(giii.time.us() > 0 and giii.time.ms() >= 0)\n"
                 "print('bindings ok')\n",
                 256 * 1024);
    CHECK(alive(id));
    CHECK_CONTAINS(h.logs_text, "bindings ok");
    CHECK(h.pcm_frames == 1900 && h.pcm_open == 1 && h.pcm_close == 1);
    CHECK(h.cam_open == 1 && h.mic_open == 1 && h.sensor_open == 2);
    giii_sup_stop(&sup, id, GIII_OK);
    for (int i = 0; i < 5; i++) {
        giii_sup_tick(&sup);
    }
    CHECK(h.cam_close == 1 && h.mic_close == 1 && h.sensor_close == 1); /* exit reclaims leases */
}

static void test_usb_output(void)
{
    setup();
    memset(&u, 0, sizeof(u));
    giii_owner_t id =
        run_main("assert(giii.usb.mode() == 'controller')\n"
                 "assert(giii.usb.open('hid'))\n"
                 "assert(select(2, giii.usb.open('midi')) == 'GIII_ERR_STATE')\n"
                 "assert(giii.usb.pad{buttons = 0x0103, hat = 2, x = -127, rz = 127})\n"
                 "assert(not pcall(giii.usb.pad, {x = 300}))\n"
                 "assert(not pcall(giii.usb.keys, 0, {4, 5, 6, 7, 8, 9, 10}))\n"
                 "assert(giii.usb.keys(2, {4}))\n"
                 "assert(giii.usb.midi(0x90, 60, 100))\n"
                 "giii.usb.close()\n"
                 "print('usb ok')\n",
                 128 * 1024);
    CHECK(alive(id));
    CHECK_CONTAINS(h.logs_text, "usb ok");
    CHECK(u.leases == 2 && u.closes == 1 && u.sends == 3);
    CHECK(u.what == 3 && u.len == 3 && u.data[0] == 0x90 && u.data[2] == 100);
}

static uint32_t all_perms(void *ctx, const giii_app_desc_t *d)
{
    (void)ctx;
    (void)d;
    return 0xFFFFu;
}

static void test_external_bus(void)
{
    setup();
    sup.cfg.permissions_for = all_perms;
    giii_i2c_fake_init(&s_i2c, &s_i2c_bus);
    giii_i2c_fake_dev_t *light = giii_i2c_fake_add(&s_i2c, 0x23);
    light->regs[0] = 0x01;
    light->regs[1] = 0xF4;
    giii_bus_ops_t ops = {.i2c_xfer = fbus_xfer};
    uint8_t n;
    const giii_bus_port_t *ports = giii_bus_ports_cores3(false, &n);
    giii_bus_init(&s_bus, &ops, ports, n, 500);
    giii_devreg_init(&s_devs);
    s_bus_on = true;
    /* a driver: reads a sensor no firmware knows, publishes it as a feature */
    const char *files[] = {
        "main.lua",
        "assert(#giii.bus.ports() == 3)\n"
        "-- the internal bus, the PMIC and the flash pins are not reachable from here\n"
        "assert(giii.bus.open('internal', {i2c = {0x34}}) == nil)\n"
        "assert(giii.bus.open('I2C0', {i2c = {0x34}}) == nil)\n"
        "local _, e = giii.bus.open('B', {i2c = {0x34}})\n"
        "assert(e == 'GIII_ERR_UNSUPPORTED')\n"
        "assert(giii.bus.open('A', {i2c = {0x00}}) == nil) -- no general call / scans\n"
        "local h = assert(giii.bus.open('A', {i2c = {0x23}}))\n"
        "assert(giii.bus.i2c(h, 0x34, '\\0', 1) == nil) -- only its own address\n"
        "local d = assert(giii.bus.i2c(h, 0x23, '\\0', 2))\n"
        "local lux = (d:byte(1) * 256 + d:byte(2)) / 1.2\n"
        "assert(giii.devices.provide('sensor.light', 'BH1750', 'lx'))\n"
        "assert(giii.devices.provide('input.gamepad') == nil) -- not the OS's inputs\n"
        "assert(giii.devices.publish('sensor.light', lux))\n"
        "assert(giii.devices.find('sensor.light').value[1] > 400)\n"
        "assert(giii.devices.find('sensor.co2') == nil)\n"
        "print('bus ok')\n",
        NULL};
    bundle(0, files);
    s_desc[0] = (giii_app_desc_t){.id = "dev.giiicon.tests.lua",
                                  .sdk_min = GIII_SDK_VERSION,
                                  .runtime = "lua",
                                  .entry = "main.lua",
                                  .mem_request = 128 * 1024,
                                  .mem_min = 128 * 1024,
                                  .permissions = GIII_PERM_EXTERNAL_BUS,
                                  .image = s_bundles[0],
                                  .image_size = s_bundle_len[0]};
    giii_owner_t id = GIII_OWNER_NONE;
    char why[200];
    CHECK(giii_sup_launch(&sup, &s_desc[0], true, &id, why, sizeof(why)) == GIII_OK);
    for (int i = 0; i < 3; i++) {
        giii_sup_tick(&sup);
    }
    CHECK(alive(id));
    CHECK_CONTAINS(h.logs_text, "bus ok");
    CHECK(giii_devreg_has(&s_devs, "sensor.light"));
    /* without the permission: nothing */
    const char *files2[] = {"main.lua",
                            "local _, e = giii.bus.open('A', {i2c = {0x23}})\n"
                            "assert(e == 'GIII_ERR_DENIED')\n"
                            "assert(giii.devices.provide('sensor.x') == nil)\n"
                            "print('denied ok')\n",
                            NULL};
    bundle(1, files2);
    giii_owner_t id2 = launch_bundle(1, 128 * 1024);
    CHECK(alive(id2));
    CHECK_CONTAINS(h.logs_text, "denied ok");
    /* the driver ends: its lease and its feature go */
    giii_sup_stop(&sup, id, GIII_OK);
    for (int i = 0; i < 5; i++) {
        giii_sup_tick(&sup);
    }
    CHECK(!giii_devreg_has(&s_devs, "sensor.light"));
    for (int i = 0; i < GIII_BUS_LEASES; i++) {
        CHECK(!s_bus.l[i].used);
    }
    s_bus_on = false;
    sup.cfg.permissions_for = NULL;
}

static void test_timers_and_ticks(void)
{
    setup();
    giii_owner_t id = run_main("n_once, n_every, ticks = 0, 0, 0\n"
                               "giii.timer.after(0, function() n_once = n_once + 1 end)\n"
                               "local t = giii.timer.every(10, function(id)\n"
                               "  n_every = n_every + 1\n"
                               "  if n_every == 3 then giii.timer.cancel(id) end\n"
                               "end)\n"
                               "giii.on('tick', function() ticks = ticks + 1\n"
                               "  print('state', n_once, n_every, ticks) end)\n",
                               128 * 1024);
    CHECK(alive(id));
    for (int i = 0; i < 8; i++) {
        h.now += 20000;
        post(id, GIII_EVT_TICK, 0, 0);
    }
    CHECK_CONTAINS(h.last_log, "state\t1\t3\t8");
}

/* Reload in place, many times: leases and memory do not grow, a bad bundle keeps the old code. */
static void test_hot_reload_does_not_leak(void)
{
    setup();
    const char *files[] = {"main.lua",
                           "local a = giii.audio.open(16000, 1)\n"
                           "local c = giii.camera.open(160, 120)\n"
                           "local s = giii.sensors.open('accel')\n"
                           "local m = giii.audio.mic_open(16000)\n"
                           "local sp = giii.gfx.sprite(8, 8, string.rep('\\255', 128))\n"
                           "giii.timer.every(10, function() end)\n"
                           "big = {} for i = 1, 2000 do big[i] = tostring(i) end\n"
                           "giii.on('input', function() print('version 1') end)\n",
                           NULL};
    bundle(0, files);
    giii_owner_t id = launch_bundle(0, 1024 * 1024);
    CHECK(alive(id));
    char why[200];
    uint32_t mem_second = 0;
    for (int i = 0; i < 20; i++) {
        CHECK(giii_lua_reload(&rt, id, s_bundles[0], s_bundle_len[0], why, sizeof(why)) == GIII_OK);
        giii_lua_stats_t st;
        CHECK(giii_lua_stats(&rt, id, &st) == GIII_OK);
        if (i == 1) {
            mem_second = st.mem_bytes;
        }
        if (i == 19) {
            CHECK(st.reloads == 20);
            long diff = (long)st.mem_bytes - (long)mem_second;
            if (diff < -1024 || diff > 1024) {
                fprintf(stderr, "  memory after reload 2: %u, after 20: %u\n", mem_second,
                        st.mem_bytes);
            }
            CHECK(diff >= -1024 && diff <= 1024);
        }
    }
    /* every lease the old code held was given back before the new code took its own */
    CHECK(h.pcm_open == 21 && h.pcm_close == 20);
    CHECK(h.cam_open == 21 && h.cam_close == 20);
    CHECK(h.sensor_open == 21 && h.sensor_close == 20);
    CHECK(h.mic_open == 21 && h.mic_close == 20);

    /* a syntax error leaves version 1 running */
    const char *broken[] = {"main.lua", "giii.on('input', function() print('version 2') end", NULL};
    bundle(1, broken);
    CHECK(giii_lua_reload(&rt, id, s_bundles[1], s_bundle_len[1], why, sizeof(why)) ==
          GIII_ERR_CORRUPT);
    CHECK_CONTAINS(why, "main.lua:1:");
    post(id, GIII_EVT_INPUT, 4, 1);
    CHECK_CONTAINS(h.last_log, "version 1");
    const char *v2[] = {"main.lua", "giii.on('input', function() print('version 2') end)", NULL};
    bundle(1, v2);
    CHECK(giii_lua_reload(&rt, id, s_bundles[1], s_bundle_len[1], why, sizeof(why)) == GIII_OK);
    post(id, GIII_EVT_INPUT, 4, 1);
    CHECK_CONTAINS(h.last_log, "version 2");
    CHECK(h.pcm_close == 21 && h.cam_close == 21); /* v1's leases went with it */
}

/* The examples, bundled from disk the way the device bundles an installed package. */
static void test_examples_run(void)
{
    static const char *const names[] = {"hello_ui",  "puzzle", "imu",        "camera",
                                        "recorder",  "widget", "usb_pad",    "usb_midi",
                                        "usb_input", "bh1750", "light_meter"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        setup();
        static giii_fs_t fs;
        char root[512];
        (void)snprintf(root, sizeof(root), "%s/%s", GIII_EXAMPLES, names[i]);
        giii_fs_posix_init(&fs, root);
        const char *dirs[] = {""}, *prefixes[] = {""};
        uint8_t *img = NULL;
        size_t len = 0;
        char why[200] = "";
        giii_err_t err = giii_lua_bundle_dirs(&fs, dirs, prefixes, 1, &img, &len, why, sizeof(why));
        if (err != GIII_OK) {
            fprintf(stderr, "  %s: %s (%s)\n", names[i], giii_err_name(err), why);
        }
        CHECK(err == GIII_OK);
        if (err != GIII_OK) {
            continue;
        }
        memcpy(s_bundles[0], img, len < sizeof(s_bundles[0]) ? len : 0);
        CHECK(len < sizeof(s_bundles[0]));
        s_bundle_len[0] = len;
        free(img);
        giii_owner_t id = launch_bundle(0, 1024 * 1024);
        post(id, GIII_EVT_FOREGROUND, 0, 0);
        post(id, GIII_EVT_INPUT, 2 | (1 << 8), 100 | (60 << 16)); /* pointer down */
        post(id, GIII_EVT_INPUT, 2 | (3 << 8), 100 | (60 << 16)); /* pointer up */
        post(id, GIII_EVT_INPUT, 4 | (GIII_BTN_A << 16), 1);      /* A pressed */
        post(id, GIII_EVT_INPUT, 4 | (GIII_BTN_B << 16), 1);      /* B pressed */
        post(id, GIII_EVT_USER + 2, 1, 0); /* a camera frame (handle 0 = frame 0: refused) */
        for (int t = 0; t < 40; t++) {
            h.now += 33000;
            post(id, GIII_EVT_TICK, 0, 0);
        }
        if (!alive(id)) {
            fprintf(stderr, "  %s stopped: %s\n", names[i], rt.last_exit.last_error);
        }
        CHECK(alive(id));
        CHECK(h.presents > 0);
    }
}

static void test_optional_app_host(void)
{
    setup();
    host.app = NULL;
    giii_owner_t id = run_main("local value = 1", 1024 * 1024);
    CHECK(id != GIII_OWNER_NONE);
    CHECK(alive(id));
    teardown();
    CHECK(state_of(id) == GIII_APP_STOPPED);
    host.app = &apphost;
}

int main(void)
{
    RUN(test_optional_app_host);
    RUN(test_bundle_checks);
    RUN(test_hello_draws_requires_and_takes_input);
    RUN(test_sandbox_has_no_way_out);
    RUN(test_runaway_code_is_stopped);
    RUN(test_unhookable_paths_are_closed);
    RUN(test_exit_cannot_be_caught);
    RUN(test_apps_are_isolated);
    RUN(test_bindings_return_values_and_errors);
    RUN(test_usb_output);
    RUN(test_external_bus);
    RUN(test_timers_and_ticks);
    RUN(test_hot_reload_does_not_leak);
    RUN(test_examples_run);
    teardown();
    TEST_EXIT();
}
