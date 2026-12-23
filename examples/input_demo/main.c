/*
 * Input sample (#13): one app using both the raw API (pointer / gestures for
 * menus) and the logical API (game actions from a profile), fed by the touch
 * panel's soft controls and a USB gamepad. Runs on the PC with scripted input:
 *
 *   ./build/host/input_demo tests/fixtures/input/gamepad-default.json
 *
 * The SDK surface for apps is still to come (#27); this drives the OS-side
 * router directly, which is what the SDK calls will forward to.
 */
#include <stdio.h>
#include <string.h>

#include "giii/input/adapters.h"
#include "giii/input/input.h"
#include "giii/input/touch.h"

#define APP ((giii_owner_t)1)

static giii_input_router_t s_r;
static giii_input_profile_t s_profile;
static int64_t s_now;

static int64_t now(void *ctx)
{
    (void)ctx;
    return s_now;
}

static void deliver(void *ctx, giii_owner_t to, const giii_input_event_t *ev)
{
    (void)ctx;
    char line[160];
    giii_input_describe(ev, line, sizeof(line));
    if (ev->kind == GIII_IN_ACTION) {
        const char *name =
            ev->code >= 1 && ev->code <= s_profile.nactions ? s_profile.actions[ev->code - 1] : "?";
        printf("[app %u] logical %-6s %s\n", to, name, line);
    } else {
        printf("[app %u] raw     %s\n", to, line);
    }
}

static void reserved(void *ctx, giii_reserved_t what)
{
    (void)ctx;
    printf("[os] reserved %s -> shell\n", what == GIII_RESERVED_HOME ? "HOME" : "EMERGENCY");
}

/* Generic gamepad: 16 buttons, hat, two 8-bit sticks. */
static const uint8_t k_desc[] = {
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x10, 0x81, 0x02, 0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x75, 0x04,
    0x95, 0x01, 0x81, 0x42, 0x75, 0x04, 0x95, 0x01, 0x81, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x32,
    0x09, 0x35, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x04, 0x81, 0x02, 0xC0,
};

int main(int argc, char **argv)
{
    if (argc < 2) {
        (void)fprintf(stderr, "usage: %s <profile.json>\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (f == NULL) {
        perror(argv[1]);
        return 2;
    }
    static char json[8192];
    size_t n = fread(json, 1, sizeof(json), f);
    (void)fclose(f);
    char why[128];
    if (giii_input_profile_from_json(&s_profile, json, n, why, sizeof(why)) != GIII_OK) {
        (void)fprintf(stderr, "profile refused: %s\n", why);
        return 1;
    }
    s_profile.app[0] = '\0'; /* use it as the default for this demo */

    giii_platform_t plat;
    memset(&plat, 0, sizeof(plat));
    plat.monotonic_us = now;
    giii_input_config_t cfg = {.platform = &plat, .deliver = deliver, .reserved = reserved};
    giii_input_init(&s_r, &cfg);
    giii_input_set_profile(&s_r, &s_profile, NULL, 0);
    giii_input_set_focus(&s_r, APP, "dev.giiicon.examples.input");

    giii_touch_config_t tc;
    giii_touch_default_config(&tc);
    tc.softpad = true;
    giii_touch_t touch;
    giii_touch_init(&touch, &s_r, &tc);

    puts("-- menu: tap on the screen (raw pointer + gesture)");
    giii_touch_sample_t p = {200, 40, 0};
    giii_touch_frame(&touch, &p, 1, s_now += 1000);
    giii_touch_frame(&touch, NULL, 0, s_now += 80000);

    puts("-- game: soft D-pad right, then soft A (logical actions)");
    p = (giii_touch_sample_t){110, 160, 0};
    giii_touch_frame(&touch, &p, 1, s_now += 1000);
    giii_touch_sample_t two[2] = {{110, 160, 0}, {284, 126, 1}};
    giii_touch_frame(&touch, two, 2, s_now += 50000);
    giii_touch_frame(&touch, NULL, 0, s_now += 50000);

    puts("-- gamepad plugged in: stick right while A is held, then unplugged mid-press");
    giii_hid_input_t pad;
    if (giii_hid_input_open(&pad, &s_r, GIII_DEV_USB_HID, "gamepad", 0, 0, k_desc, sizeof(k_desc),
                            why, sizeof(why)) != GIII_OK) {
        (void)fprintf(stderr, "gamepad refused: %s\n", why);
        return 1;
    }
    const uint8_t press[] = {0x01, 0x00, 0x08, 0xF0, 0x80, 0x80, 0x80};
    giii_hid_input_report(&pad, press, sizeof(press), s_now += 1000);
    uint8_t jump = giii_input_profile_find_action(&s_profile, "jump");
    printf("[game] poll: jump=%d right=%d\n", giii_input_action_down(&s_r, 0, jump),
           giii_input_action_down(&s_r, 0, giii_input_profile_find_action(&s_profile, "right")));
    giii_hid_input_close(&pad);
    printf("[game] poll after unplug: jump=%d\n", giii_input_action_down(&s_r, 0, jump));

    puts("-- swipe up from the bottom edge");
    p = (giii_touch_sample_t){160, 236, 0};
    giii_touch_frame(&touch, &p, 1, s_now += 1000);
    p.y = 180;
    giii_touch_frame(&touch, &p, 1, s_now += 50000);
    giii_touch_frame(&touch, NULL, 0, s_now += 50000);
    return 0;
}
