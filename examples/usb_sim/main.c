/*
 * Host simulator for the USB companion (#20): the device's management server
 * on the PC, speaking the protocol on stdin / stdout. The CLI, the GUI and the
 * end-to-end test talk to it exactly as to a device:
 *
 *   giii usb --sim "build/host/giii_usb_sim --approve yes" list
 *
 * --root DIR  keeps packages in DIR/sd and the package DB in DIR/sys (default: in memory)
 * --approve   yes | no: how the simulated owner answers prompts (default yes)
 * --noise     writes unframed boot text to stdout first, as a real console would
 * Prompts are shown on stderr. Lua packages (#10) really run: RUN starts them under a
 * supervisor with the Lua runtime (no screen or audio), RUN again hot-reloads them, and
 * what they print arrives as LOG frames. OS updates (#28) go into two RAM slots through the
 * real update core, trusting the development OS key (examples/usb_sim/os_sim.c).
 */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "giii/gfx/font.h"
#include "giii/lua/runtime.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii/settings.h"
#include "giii/storage/memfs.h"
#include "giii/usb/server.h"
#include "os_sim.h"

static giii_usb_server_t srv;
static bool approve = true;
static bool asked;
static uint32_t token;

static int64_t now_us(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static giii_err_t tx(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    while (n > 0) {
        ssize_t w = write(STDOUT_FILENO, p, n);
        if (w <= 0) {
            return GIII_ERR_IO;
        }
        p += w;
        n -= (size_t)w;
    }
    return GIII_OK;
}

static void on_confirm(void *ctx, const giii_usb_confirm_t *c)
{
    (void)ctx;
    (void)fprintf(stderr, "[device] prompt %u: %s - %s -> %s\n", c->ask, c->subject, c->detail,
                  approve ? "approved" : "declined");
    token = c->token;
    asked = true; /* answered from the main loop, as a touch would be */
}

/* --- apps: a supervisor with the Lua runtime ------------------------------------------- */

static giii_pkgmgr_t pm;
static giii_platform_fake_t fake;
static giii_platform_t plat;
static giii_supervisor_t sup;
static giii_app_instance_t apps[4];
static giii_lua_runtime_t lua;
static uint16_t screen_px[320 * 240];
static giii_canvas_t screen;
static giii_launch_info_t run_info;
static uint8_t *run_image;
static giii_owner_t run_owner = GIII_OWNER_NONE;

static void app_log(void *ctx, giii_owner_t o, int level, const char *msg, size_t len)
{
    (void)ctx;
    (void)o;
    char line[260];
    (void)snprintf(line, sizeof(line), "%.*s", (int)(len < 256 ? len : 256), msg);
    giii_usb_server_log(&srv, level >= 3 ? 'E' : 'I', "app", line, now_us());
}

static giii_canvas_t *surface(void *ctx, giii_owner_t o)
{
    (void)ctx;
    (void)o;
    return &screen;
}

static giii_feature_status_t app_feature(void *ctx, giii_owner_t o, const char *name);
static giii_wasm_host_t app_host = {.feature = app_feature, .log = app_log, .surface = surface};
static giii_lua_host_t lua_host = {.app = &app_host};

static int64_t lua_now(void *ctx)
{
    (void)ctx;
    return now_us();
}

static giii_err_t bundle(const giii_launch_info_t *li, uint8_t **img, size_t *len, char *why,
                         size_t n)
{
    char dir[160];
    (void)snprintf(dir, sizeof(dir), "/packages/%.64s/%.64s", li->manifest.id, li->rec.dir);
    const char *dirs[] = {dir}, *prefixes[] = {""};
    return giii_lua_bundle_dirs(pm.fs, dirs, prefixes, 1, img, len, why, n);
}

static giii_err_t on_run(void *ctx, const char *id, char *why, size_t n)
{
    (void)ctx;
    (void)fprintf(stderr, "[device] run %s\n", id);
    giii_err_t err = giii_pkgmgr_verify(&pm, id, why, n);
    static giii_launch_info_t li;
    if (err == GIII_OK) {
        err = giii_pkgmgr_launch_info(&pm, id, &li, why, n);
    }
    if (err == GIII_OK && strcmp(li.manifest.runtime, "lua") != 0) {
        giii_usb_server_log(&srv, 'I', "sim", "app started", now_us()); /* not simulated */
        return GIII_OK;
    }
    uint8_t *img = NULL;
    size_t len = 0;
    if (err == GIII_OK) {
        err = bundle(&li, &img, &len, why, n);
    }
    if (err != GIII_OK) {
        return err;
    }
    giii_app_instance_t *a = run_owner != GIII_OWNER_NONE ? giii_sup_app(&sup, run_owner) : NULL;
    if (a != NULL && a->state != GIII_APP_STOPPED && a->state != GIII_APP_FAILED &&
        strcmp(a->desc->id, id) == 0) {
        err = giii_lua_reload(&lua, run_owner, img, len, why, n); /* developer hot reload */
        free(img);
        if (err == GIII_OK) {
            giii_usb_server_log(&srv, 'I', "sim", "app reloaded", now_us());
        }
        return err;
    }
    if (a != NULL && a->state != GIII_APP_STOPPED && a->state != GIII_APP_FAILED) {
        (void)giii_sup_stop(&sup, run_owner, GIII_OK);
        for (int i = 0; i < 4; i++) {
            giii_sup_tick(&sup);
        }
    }
    free(run_image);
    run_image = img;
    run_info = li;
    run_info.desc.image = img;
    run_info.desc.image_size = len;
    err = giii_sup_launch(&sup, &run_info.desc, true, &run_owner, why, n);
    if (err == GIII_OK) {
        giii_usb_server_log(&srv, 'I', "sim", "app started", now_us());
    }
    return err;
}

/* The simulator has a screen (an off-screen canvas) and nothing else. */
static giii_feature_status_t sim_feature(void *ctx, const char *name)
{
    (void)ctx;
    return strcmp(name, "display") == 0 ? GIII_FEATURE_SUPPORTED : GIII_FEATURE_UNSUPPORTED;
}

static giii_feature_status_t app_feature(void *ctx, giii_owner_t o, const char *name)
{
    (void)o;
    return sim_feature(ctx, name);
}

static void start_apps(void)
{
    giii_platform_fake_init(&fake, &plat);
    giii_supervisor_config_t cfg = {.platform = &plat,
                                    .max_apps = 4,
                                    .mem_pool_bytes = 16u << 20,
                                    .stop_deadline_us = 1000000,
                                    .events_per_round = 8,
                                    .feature_query = sim_feature};
    (void)giii_sup_init(&sup, &cfg, apps);
    giii_canvas_init(&screen, screen_px, 320, 240, 320);
    app_host.font = giii_font_builtin();
    (void)giii_lua_runtime_init(&lua, &sup, &lua_host);
    lua.now_us = lua_now;
    (void)giii_sup_add_runtime(&sup, &lua.runtime);
}

static void tick_apps(void)
{
    static int64_t next_tick;
    fake.now_us = now_us();
    if (run_owner != GIII_OWNER_NONE && fake.now_us >= next_tick) {
        next_tick = fake.now_us + 33000;
        giii_event_t e = {.type = GIII_EVT_TICK, .key = 0x7401, .t_us = fake.now_us};
        (void)giii_sup_post(&sup, run_owner, &e);
    }
    giii_sup_tick(&sup);
}

static void devinfo(void *ctx, giii_usb_devinfo_t *d)
{
    (void)ctx;
    (void)snprintf(d->name, sizeof(d->name), "GiiiCon (simulator)");
    (void)snprintf(d->board, sizeof(d->board), "m5stack-cores3-lite");
    d->sdk = GIII_SDK_VERSION; /* the same value the package manager checks against */
    os_sim_devinfo(d);
}

/* Settings (#24): the owner of this simulated device chose some values, including secrets and
 * per-device ones that an export must leave out. */
static giii_settings_t *settings;

static void settings_start(void)
{
    settings = calloc(1, sizeof(*settings));
    if (settings == NULL) {
        return;
    }
    giii_settings_init(settings, NULL, NULL);
    giii_settings_register_os(settings);
    static const char *const owner[][2] = {
        {"display.brightness", "35"},       {"sound.volume", "20"},
        {"display.large_text", "true"},     {"time.timezone", "Europe/Berlin"},
        {"net.wifi_ssid", "SimNet"},        {"net.wifi_password", "sim-secret-pass"},
        {"account.token", "sim-token-123"}, {"device.id", "sim-device-0001"}};
    for (size_t i = 0; i < sizeof(owner) / sizeof(owner[0]); i++) {
        int k = giii_settings_find(settings, owner[i][0]);
        giii_set_val_t v;
        char why[96];
        if (k >= 0 && giii_settings_parse_value(&settings->desc[k], owner[i][1], &v, why,
                                                sizeof(why)) == GIII_OK) {
            (void)giii_settings_set_user(settings, owner[i][0], &v, why, sizeof(why));
        }
    }
}

static size_t settings_export(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    return settings != NULL ? giii_settings_export(settings, out, cap) : 0;
}

static void on_state(void *ctx, uint8_t link, const char *op)
{
    (void)ctx;
    (void)fprintf(stderr, "[device] %s: %s\n", giii_usb_link_name(link), op);
}

static bool all_runtimes(void *ctx, const char *rt)
{
    (void)ctx;
    (void)rt;
    return true;
}

int main(int argc, char **argv)
{
    const char *root = NULL;
    bool noise = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) {
            root = argv[++i];
        } else if (strcmp(argv[i], "--approve") == 0 && i + 1 < argc) {
            approve = strcmp(argv[++i], "yes") == 0;
        } else if (strcmp(argv[i], "--noise") == 0) {
            noise = true;
        } else {
            (void)fprintf(stderr, "usage: %s [--root DIR] [--approve yes|no] [--noise]\n", argv[0]);
            return 2;
        }
    }
    static giii_memfs_t sd_mem, sys_mem;
    static giii_fs_t sd, sys;
    static char sd_root[512], sys_root[512];
    if (root != NULL) {
        (void)snprintf(sd_root, sizeof(sd_root), "%s/sd", root);
        (void)snprintf(sys_root, sizeof(sys_root), "%s/sys", root);
        (void)mkdir(root, 0755);
        (void)mkdir(sd_root, 0755);
        (void)mkdir(sys_root, 0755);
        giii_fs_posix_init(&sd, sd_root);
        giii_fs_posix_init(&sys, sys_root);
    } else {
        giii_memfs_init(&sd_mem, &sd, 16u << 20);
        giii_memfs_init(&sys_mem, &sys, 1u << 20);
    }
    if (giii_pkgmgr_init(&pm, &sd, &sys, "/data/dev.giiicon.os/pkgdb") != GIII_OK) {
        (void)fprintf(stderr, "package manager init failed\n");
        return 1;
    }
    pm.runtime_available = all_runtimes;
    (void)giii_pkgmgr_reconcile(&pm, NULL);
    giii_usb_server_config_t cfg = {.pm = &pm,
                                    .write = tx,
                                    .confirm = on_confirm,
                                    .run = on_run,
                                    .devinfo = devinfo,
                                    .state = on_state,
                                    .settings_export = settings_export};
    os_sim_init(&cfg);
    settings_start();
    if (giii_usb_server_init(&srv, &cfg) != GIII_OK) {
        return 1;
    }
    start_apps();
    if (noise) {
        static const char boot[] = "ESP-ROM:esp32s3-20210327\r\nI (24) boot: simulated boot\r\n";
        (void)tx(NULL, (const uint8_t *)boot, sizeof(boot) - 1);
    }
    uint8_t buf[4096];
    for (;;) {
        struct pollfd p = {.fd = STDIN_FILENO, .events = POLLIN};
        int r = poll(&p, 1, 10);
        if (r > 0) {
            ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
            if (n <= 0) {
                break; /* the PC closed the port */
            }
            giii_usb_server_feed(&srv, buf, (size_t)n, now_us());
        }
        if (asked) {
            asked = false;
            (void)giii_usb_answer(&srv, token, approve);
        }
        giii_usb_server_tick(&srv, now_us());
        tick_apps();
    }
    giii_usb_server_disconnect(&srv);
    giii_usb_server_deinit(&srv);
    giii_pkgmgr_deinit(&pm);
    return 0;
}
