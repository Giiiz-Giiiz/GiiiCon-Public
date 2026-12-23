/*
 * libFuzzer target: the Lua runtime (#10). The input is either a bundle ("GLB1") or,
 * otherwise, the source of main.lua. Whatever checks is started under a supervisor with a
 * small memory and instruction budget and gets a few events: nothing may crash, hang or
 * leak, however hostile the code.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "giii/lua/runtime.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"

/* cmd.c draws text with the built-in font; the fuzzer has no screen, so no font either */
const uint8_t giii_font_builtin_data[1];
const size_t giii_font_builtin_len = 0;
const uint8_t giii_font_large_data[1];
const size_t giii_font_large_len = 0;

static giii_platform_fake_t fake;
static giii_platform_t plat;
static giii_supervisor_t sup;
static giii_app_instance_t apps[2];
static giii_lua_runtime_t rt;
static giii_wasm_host_t app_host;
static giii_lua_host_t host = {.app = &app_host};
static uint8_t bundle[1 << 16];

static int64_t clock_us(void *ctx)
{
    (void)ctx;
    return fake.now_us += 5;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const uint8_t *img = data;
    size_t len = size;
    if (size < 4 || memcmp(data, "GLB1", 4) != 0) {
        size_t off = 0;
        if (!giii_lua_bundle_begin(bundle, sizeof(bundle), &off) ||
            !giii_lua_bundle_add(bundle, sizeof(bundle), &off, "main.lua", data, size)) {
            return 0;
        }
        img = bundle;
        len = off;
    }
    giii_platform_fake_init(&fake, &plat);
    giii_supervisor_config_t cfg = {.platform = &plat,
                                    .max_apps = 2,
                                    .mem_pool_bytes = 1u << 20,
                                    .stop_deadline_us = 1000,
                                    .events_per_round = 8};
    (void)giii_sup_init(&sup, &cfg, apps);
    (void)giii_lua_runtime_init(&rt, &sup, &host);
    rt.now_us = clock_us;
    rt.steps_per_event = 50000;
    (void)giii_sup_add_runtime(&sup, &rt.runtime);
    char why[160];
    if (giii_lua_check_bundle(&rt, img, len, "main.lua", why, sizeof(why)) != GIII_OK) {
        return 0;
    }
    giii_app_desc_t d = {.id = "dev.giiicon.fuzz.lua",
                         .sdk_min = GIII_SDK_VERSION,
                         .runtime = "lua",
                         .entry = "main.lua",
                         .mem_request = 192 * 1024,
                         .mem_min = 192 * 1024,
                         .image = img,
                         .image_size = len};
    giii_owner_t id = GIII_OWNER_NONE;
    if (giii_sup_launch(&sup, &d, true, &id, why, sizeof(why)) == GIII_OK) {
        static const uint16_t types[] = {GIII_EVT_INPUT, GIII_EVT_TICK, GIII_EVT_USER,
                                         GIII_EVT_BACKGROUND, GIII_EVT_FOREGROUND};
        for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
            giii_event_t e = {.type = types[i], .a = 2 | (3 << 8), .b = 10 | (10 << 16)};
            (void)giii_sup_post(&sup, id, &e);
            giii_sup_tick(&sup);
        }
        (void)giii_sup_stop(&sup, id, GIII_OK);
        for (int i = 0; i < 4; i++) {
            fake.now_us += 10000;
            giii_sup_tick(&sup);
        }
    }
    return 0;
}
