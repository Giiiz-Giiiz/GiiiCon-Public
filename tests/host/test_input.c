#include "giii/input/adapters.h"
#include "giii/input/input.h"
#include "giii/input/touch.h"
#include "giii/platform_fake.h"
#include "giii_test.h"

#define MAX_REC 8192
#define APP1 ((giii_owner_t)1)
#define APP2 ((giii_owner_t)2)
#define SHELL ((giii_owner_t)3)
#define OVERLAY ((giii_owner_t)0)

typedef struct {
    giii_owner_t to;
    giii_input_event_t ev;
} rec_t;

static rec_t s_rec[MAX_REC];
static int s_nrec;
static int s_home;
static int s_emergency;
static giii_platform_fake_t s_fake;
static giii_platform_t s_plat;
static giii_input_router_t s_r;

static void on_deliver(void *ctx, giii_owner_t to, const giii_input_event_t *ev)
{
    (void)ctx;
    if (s_nrec < MAX_REC) {
        s_rec[s_nrec].to = to;
        s_rec[s_nrec].ev = *ev;
        s_nrec++;
    }
}

static void on_reserved(void *ctx, giii_reserved_t what)
{
    (void)ctx;
    if (what == GIII_RESERVED_HOME) {
        s_home++;
    } else {
        s_emergency++;
    }
}

static void setup(void)
{
    memset(s_rec, 0, sizeof(s_rec));
    s_nrec = 0;
    s_home = 0;
    s_emergency = 0;
    giii_platform_fake_init(&s_fake, &s_plat);
    s_fake.now_us = 1000000;
    giii_input_config_t cfg = {
        .platform = &s_plat, .deliver = on_deliver, .reserved = on_reserved, .ctx = NULL};
    CHECK(giii_input_init(&s_r, &cfg) == GIII_OK);
}

static void clear_rec(void)
{
    s_nrec = 0;
}

/* Number of recorded events matching (to, kind, code, value); -1 = any. */
static int count(giii_owner_t to, int kind, int code, int value)
{
    int n = 0;
    for (int i = 0; i < s_nrec; i++) {
        const rec_t *r = &s_rec[i];
        if ((to == GIII_OWNER_NONE || r->to == to) && (kind < 0 || r->ev.kind == kind) &&
            (code < 0 || r->ev.code == code) && (value == -1 || r->ev.value == value)) {
            n++;
        }
    }
    return n;
}

static uint8_t connect(uint8_t cls, const char *name)
{
    giii_input_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.cls = cls;
    snprintf(caps.name, sizeof(caps.name), "%s", name);
    caps.buttons = 0xFFFF;
    caps.axes = 0x7E;
    uint8_t dev = 0;
    CHECK(giii_input_connect(&s_r, &caps, &dev) == GIII_OK);
    return dev;
}

static giii_input_profile_t s_p;

static void load_profile(const char *name, giii_input_profile_t *p, giii_err_t expect, char *why,
                         size_t why_len)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/input/%s", GIII_FIXTURES, name);
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    if (f == NULL) {
        return;
    }
    static char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    giii_err_t err = giii_input_profile_from_json(p, buf, n, why, why_len);
    if (err != expect) {
        fprintf(stderr, "%s: got %d (%s)\n", name, err, why);
    }
    CHECK(err == expect);
}

static uint8_t simple_profile(void)
{
    giii_input_profile_init(&s_p, "test");
    CHECK(giii_input_profile_bind(&s_p, 0, GIII_BTN_A, "jump", 0) == GIII_OK);
    CHECK(giii_input_profile_bind(&s_p, 0, GIII_BTN_B, "fire", 0) == GIII_OK);
    char why[96];
    CHECK(giii_input_set_profile(&s_r, &s_p, why, sizeof(why)) == GIII_OK);
    return giii_input_profile_find_action(&s_p, "jump");
}

/* --- reserved HOME ---------------------------------------------------------- */

static void test_home_is_reserved_and_never_delivered(void)
{
    setup();
    uint8_t pad = connect(GIII_DEV_USB_HID, "pad");
    giii_input_set_focus(&s_r, APP1, "app.one");
    simple_profile();
    clear_rec();
    giii_input_button(&s_r, pad, GIII_BTN_HOME, true, s_fake.now_us);
    giii_input_button(&s_r, pad, GIII_BTN_HOME, false, s_fake.now_us + 100000);
    CHECK(s_home == 1);
    CHECK(count(GIII_OWNER_NONE, GIII_IN_BUTTON, GIII_BTN_HOME, -1) == 0);
    CHECK(s_nrec == 0);

    /* No profile can bind HOME: it is refused with an explanation. */
    giii_input_profile_t p;
    giii_input_profile_init(&p, "evil");
    giii_input_profile_action(&p, "pause");
    p.bind[0].code = GIII_BTN_HOME;
    p.bind[0].action = 1;
    p.nbind = 1;
    char why[96] = "";
    CHECK(giii_input_set_profile(&s_r, &p, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK_CONTAINS(why, "HOME is reserved");

    /* Even a profile that bypassed validation cannot see HOME: it is handled first. */
    s_r.profiles[0].bind[0].code = GIII_BTN_HOME;
    giii_input_button(&s_r, pad, GIII_BTN_HOME, true, s_fake.now_us);
    giii_input_button(&s_r, pad, GIII_BTN_HOME, false, s_fake.now_us);
    CHECK(s_home == 2);
    CHECK(count(GIII_OWNER_NONE, GIII_IN_ACTION, -1, -1) == 0);
}

static void test_home_hold_opens_emergency_menu(void)
{
    setup();
    uint8_t keydev = connect(GIII_DEV_GPIO, "home key");
    giii_input_set_focus(&s_r, APP1, "app.one");
    int64_t t = s_fake.now_us;
    giii_input_button(&s_r, keydev, GIII_BTN_HOME, true, t);
    giii_input_tick(&s_r, t + 1000000);
    CHECK(s_emergency == 0);
    giii_input_tick(&s_r, t + 2100000);
    CHECK(s_emergency == 1);
    giii_input_tick(&s_r, t + 3000000);
    CHECK(s_emergency == 1);
    giii_input_button(&s_r, keydev, GIII_BTN_HOME, false, t + 3100000);
    CHECK(s_home == 0); /* the long hold was the emergency menu, not HOME */
}

static void test_home_neutralises_the_foreground_app(void)
{
    setup();
    uint8_t pad = connect(GIII_DEV_USB_HID, "pad");
    uint8_t home = connect(GIII_DEV_POWER_KEY, "power");
    giii_input_set_focus(&s_r, APP1, "app.one");
    uint8_t jump = simple_profile();
    clear_rec();
    giii_input_button(&s_r, pad, GIII_BTN_A, true, s_fake.now_us);
    CHECK(giii_input_action_down(&s_r, 0, jump));
    giii_input_reserved(&s_r, GIII_RESERVED_HOME); /* what the power-key short press feeds */
    CHECK(s_home == 1);
    CHECK(!giii_input_action_down(&s_r, 0, jump));
    CHECK(count(APP1, GIII_IN_ACTION, jump, 0) == 1);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 0) == 1);
    giii_input_set_focus(&s_r, SHELL, "");
    clear_rec();
    giii_input_button(&s_r, pad, GIII_BTN_A, false, s_fake.now_us);
    CHECK(s_nrec == 0); /* the release of a pre-HOME press goes nowhere */
    (void)home;
}

/* --- focus / capture / neutral ------------------------------------------------ */

static void test_focus_change_releases_and_suppresses(void)
{
    setup();
    uint8_t pad = connect(GIII_DEV_USB_HID, "pad");
    giii_input_set_focus(&s_r, APP1, "app.one");
    uint8_t jump = simple_profile();
    clear_rec();
    giii_input_button(&s_r, pad, GIII_BTN_A, true, s_fake.now_us);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 1) == 1);
    CHECK(count(APP1, GIII_IN_ACTION, jump, 1) == 1);

    giii_input_set_focus(&s_r, APP2, "app.two");
    /* old app sees the release, flagged synthetic */
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 0) == 1);
    CHECK(count(APP1, GIII_IN_ACTION, jump, 0) == 1);
    CHECK(s_rec[s_nrec - 1].ev.flags & GIII_INF_SYNTHETIC);
    CHECK(!giii_input_action_down(&s_r, 0, jump));

    /* the new app never sees the still-held key, not even as a long press */
    s_p.bind[0].long_action = giii_input_profile_action(&s_p, "dash");
    snprintf(s_p.app, sizeof(s_p.app), "app.two");
    CHECK(giii_input_set_profile(&s_r, &s_p, NULL, 0) == GIII_OK);
    clear_rec();
    giii_input_tick(&s_r, s_fake.now_us + 5000000);
    giii_input_button(&s_r, pad, GIII_BTN_A, false, s_fake.now_us + 5000000);
    CHECK(count(APP2, -1, -1, -1) == 0);
    CHECK(s_r.stats.suppressed >= 1);

    /* a fresh press after the release works normally */
    giii_input_button(&s_r, pad, GIII_BTN_A, true, s_fake.now_us + 5100000);
    CHECK(count(APP2, GIII_IN_ACTION, jump, 1) == 1);
}

static void test_background_apps_get_nothing(void)
{
    setup();
    uint8_t pad = connect(GIII_DEV_USB_HID, "pad");
    giii_input_set_focus(&s_r, APP1, "app.one");
    giii_input_subscribe(&s_r, APP2, GIII_IN_MASK_ALL); /* subscribing is not focus */
    clear_rec();
    giii_input_button(&s_r, pad, GIII_BTN_B, true, s_fake.now_us);
    giii_input_axis(&s_r, pad, GIII_AXIS_LX, 20000, s_fake.now_us);
    CHECK(count(APP2, -1, -1, -1) == 0);
    CHECK(count(APP1, GIII_IN_BUTTON, -1, -1) == 1);
    CHECK(count(APP1, GIII_IN_AXIS, -1, -1) == 1);
}

static void test_capture_overlay_and_default_profile(void)
{
    setup();
    uint8_t pad = connect(GIII_DEV_USB_HID, "pad");
    giii_input_set_focus(&s_r, APP1, "app.one");
    giii_input_profile_t app;
    giii_input_profile_init(&app, "app");
    snprintf(app.app, sizeof(app.app), "app.one");
    giii_input_profile_bind(&app, 0, GIII_BTN_A, "shoot", 0);
    CHECK(giii_input_set_profile(&s_r, &app, NULL, 0) == GIII_OK);
    giii_input_profile_t sys;
    giii_input_profile_init(&sys, "system");
    giii_input_profile_bind(&sys, 0, GIII_BTN_A, "ok", 0);
    CHECK(giii_input_set_profile(&s_r, &sys, NULL, 0) == GIII_OK);

    giii_input_button(&s_r, pad, GIII_BTN_A, true, s_fake.now_us);
    CHECK(giii_input_action_down(&s_r, 0, 1));
    clear_rec();
    CHECK(giii_input_capture(&s_r, OVERLAY) == GIII_OK);
    CHECK(giii_input_capture(&s_r, APP2) == GIII_ERR_BUSY);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 0) == 1);
    giii_input_button(&s_r, pad, GIII_BTN_A, false, s_fake.now_us);
    giii_input_button(&s_r, pad, GIII_BTN_A, true, s_fake.now_us);
    /* the overlay gets the system mapping, never the app's */
    CHECK(count(OVERLAY, GIII_IN_ACTION, 1, 1) == 1);
    const giii_input_profile_t *p =
        giii_input_profile_for(&s_r, "", &giii_input_device(&s_r, pad)->caps);
    CHECK(p != NULL && strcmp(p->name, "system") == 0);
    giii_input_release_capture(&s_r, OVERLAY);
    CHECK(count(OVERLAY, GIII_IN_BUTTON, GIII_BTN_A, 0) == 1);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 1) == 0);
}

static void test_disconnect_returns_to_neutral(void)
{
    setup();
    giii_input_set_focus(&s_r, APP1, "dev.giiicon.examples.input");
    load_profile("gamepad-default.json", &s_p, GIII_OK, (char[96]){0}, 96);
    CHECK(giii_input_set_profile(&s_r, &s_p, NULL, 0) == GIII_OK);
    uint8_t pad = connect(GIII_DEV_USB_HID, "pad");
    CHECK(count(APP1, GIII_IN_DEVICE, GIII_DEV_USB_HID, -1) == 1);
    uint8_t right = giii_input_profile_find_action(&s_p, "right");
    uint8_t fire = giii_input_profile_find_action(&s_p, "fire");
    clear_rec();
    giii_input_button(&s_r, pad, GIII_BTN_B, true, s_fake.now_us);
    giii_input_axis(&s_r, pad, GIII_AXIS_LX, 30000, s_fake.now_us);
    CHECK(giii_input_action_down(&s_r, 0, fire));
    CHECK(giii_input_action_down(&s_r, 0, right));
    CHECK(giii_input_disconnect(&s_r, pad) == GIII_OK);
    CHECK(!giii_input_action_down(&s_r, 0, fire));
    CHECK(!giii_input_action_down(&s_r, 0, right));
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_B, 0) == 1);
    CHECK(count(APP1, GIII_IN_AXIS, GIII_AXIS_LX, 0) == 1);
    CHECK(count(APP1, GIII_IN_ACTION, right, 0) == 1);
    CHECK(s_rec[s_nrec - 1].ev.kind == GIII_IN_DEVICE && s_rec[s_nrec - 1].ev.phase == GIII_PH_UP);
    /* events from a gone device are ignored */
    clear_rec();
    giii_input_button(&s_r, pad, GIII_BTN_B, false, s_fake.now_us);
    CHECK(s_nrec == 0);
}

static void test_players_and_duplicate_keys(void)
{
    setup();
    giii_input_set_focus(&s_r, APP1, "app.one");
    char why[96];
    load_profile("all-keys-one-action.json", &s_p, GIII_OK, why, sizeof(why));
    CHECK(giii_input_set_profile(&s_r, &s_p, NULL, 0) == GIII_OK);
    uint8_t p1 = connect(GIII_DEV_USB_HID, "pad 1");
    uint8_t p2 = connect(GIII_DEV_BLE_HID, "pad 2");
    uint8_t touch = connect(GIII_DEV_SOFTPAD, "soft");
    CHECK(giii_input_device(&s_r, p1)->player == 0);
    CHECK(giii_input_device(&s_r, p2)->player == 1);
    CHECK(giii_input_device(&s_r, touch)->player == 0);
    clear_rec();
    giii_input_button(&s_r, p1, GIII_BTN_A, true, 1);
    giii_input_button(&s_r, p1, GIII_BTN_B, true, 2);
    giii_input_button(&s_r, p1, GIII_BTN_UP, true, 3);
    CHECK(count(APP1, GIII_IN_ACTION, 1, 1) == 1); /* one press of "jump" */
    giii_input_button(&s_r, p1, GIII_BTN_A, false, 4);
    giii_input_button(&s_r, p1, GIII_BTN_B, false, 5);
    CHECK(giii_input_action_down(&s_r, 0, 1));
    CHECK(!giii_input_action_down(&s_r, 1, 1));
    giii_input_button(&s_r, p2, GIII_BTN_X, true, 6);
    CHECK(giii_input_action_down(&s_r, 1, 1));
    giii_input_button(&s_r, p1, GIII_BTN_UP, false, 7);
    CHECK(!giii_input_action_down(&s_r, 0, 1));
    CHECK(count(APP1, GIII_IN_ACTION, 1, 0) == 1);
    /* HOME still works with every key taken */
    giii_input_button(&s_r, p2, GIII_BTN_HOME, true, 8);
    giii_input_button(&s_r, p2, GIII_BTN_HOME, false, 9);
    CHECK(s_home == 1);
    CHECK(!giii_input_action_down(&s_r, 1, 1));
    /* reassigning a player releases what the device held */
    CHECK(giii_input_set_player(&s_r, p2, 3) == GIII_OK);
    CHECK(giii_input_set_player(&s_r, p2, 4) == GIII_ERR_INVALID_ARG);
    CHECK(giii_input_device(&s_r, p2)->player == 3);
}

/* --- timing ------------------------------------------------------------------------ */

static void test_repeat_and_long_press(void)
{
    setup();
    giii_input_set_focus(&s_r, APP1, "dev.giiicon.examples.input");
    load_profile("gamepad-default.json", &s_p, GIII_OK, (char[96]){0}, 96);
    CHECK(giii_input_set_profile(&s_r, &s_p, NULL, 0) == GIII_OK);
    uint8_t pad = connect(GIII_DEV_GPIO, "dpad");
    uint8_t left = giii_input_profile_find_action(&s_p, "left");
    uint8_t jump = giii_input_profile_find_action(&s_p, "jump");
    uint8_t dash = giii_input_profile_find_action(&s_p, "dash");
    clear_rec();
    int64_t t = 10000000;
    giii_input_button(&s_r, pad, GIII_BTN_LEFT, true, t);
    giii_input_tick(&s_r, t + 399000);
    CHECK(count(APP1, GIII_IN_ACTION, left, 1) == 1);
    giii_input_tick(&s_r, t + 400000);
    CHECK(count(APP1, GIII_IN_ACTION, left, 1) == 2);
    giii_input_tick(&s_r, t + 480000);
    giii_input_tick(&s_r, t + 560000);
    CHECK(count(APP1, GIII_IN_ACTION, left, 1) == 4);
    giii_input_tick(&s_r, t + 2000000); /* a late tick repeats once, never a burst */
    CHECK(count(APP1, GIII_IN_ACTION, left, 1) == 5);
    giii_input_button(&s_r, pad, GIII_BTN_LEFT, false, t + 2000000);
    giii_input_tick(&s_r, t + 3000000);
    CHECK(count(APP1, GIII_IN_ACTION, left, 1) == 5);

    clear_rec();
    t = 20000000;
    giii_input_button(&s_r, pad, GIII_BTN_A, true, t);
    giii_input_tick(&s_r, t + 500000);
    CHECK(!giii_input_action_down(&s_r, 0, dash));
    giii_input_tick(&s_r, t + 600000);
    CHECK(giii_input_action_down(&s_r, 0, dash));
    CHECK(giii_input_action_down(&s_r, 0, jump));
    giii_input_button(&s_r, pad, GIII_BTN_A, false, t + 700000);
    CHECK(!giii_input_action_down(&s_r, 0, dash));
    CHECK(count(APP1, GIII_IN_ACTION, dash, 0) == 1);
}

static void test_dead_zone_and_axis_actions(void)
{
    setup();
    giii_input_set_focus(&s_r, APP1, "dev.giiicon.examples.input");
    load_profile("gamepad-default.json", &s_p, GIII_OK, (char[96]){0}, 96);
    giii_axis_binding_t *ab = &s_p.axes[s_p.naxes++];
    memset(ab, 0, sizeof(*ab));
    ab->axis = GIII_AXIS_RT;
    ab->action_analog = giii_input_profile_action(&s_p, "throttle");
    ab->dead_zone = 2000;
    CHECK(giii_input_set_profile(&s_r, &s_p, NULL, 0) == GIII_OK);
    uint8_t pad = connect(GIII_DEV_USB_HID, "pad");
    uint8_t left = giii_input_profile_find_action(&s_p, "left");
    uint8_t right = giii_input_profile_find_action(&s_p, "right");
    clear_rec();
    giii_input_axis(&s_r, pad, GIII_AXIS_LX, 5000, 1); /* inside dead zone */
    CHECK(!giii_input_action_down(&s_r, 0, right));
    giii_input_axis(&s_r, pad, GIII_AXIS_LX, 17000, 2); /* (17000-6000)*32767/26767 > 12000 */
    CHECK(giii_input_action_down(&s_r, 0, right));
    giii_input_axis(&s_r, pad, GIII_AXIS_LX, -40000, 3); /* clamped, flips direction */
    CHECK(!giii_input_action_down(&s_r, 0, right));
    CHECK(giii_input_action_down(&s_r, 0, left));
    CHECK(count(APP1, GIII_IN_AXIS, GIII_AXIS_LX, -32767) == 1);
    giii_input_axis(&s_r, pad, GIII_AXIS_LX, 0, 4);
    CHECK(!giii_input_action_down(&s_r, 0, left));
    uint8_t thr = giii_input_profile_find_action(&s_p, "throttle");
    giii_input_axis(&s_r, pad, GIII_AXIS_RT, 1000, 5);
    CHECK(giii_input_action_value(&s_r, 0, thr) == 0);
    giii_input_axis(&s_r, pad, GIII_AXIS_RT, -500, 6); /* triggers clamp to 0 */
    CHECK(giii_input_action_value(&s_r, 0, thr) == 0);
    giii_input_axis(&s_r, pad, GIII_AXIS_RT, 32767, 7);
    CHECK(giii_input_action_value(&s_r, 0, thr) == 32767);
    giii_input_set_focus(&s_r, APP2, "app.two");
    CHECK(giii_input_action_value(&s_r, 0, thr) == 0);
    CHECK(count(APP1, GIII_IN_ACTION, thr, 0) == 1);
}

/* --- profiles ------------------------------------------------------------------------ */

static void test_profile_import_and_validation(void)
{
    setup();
    char why[128];
    giii_input_profile_t p;
    load_profile("gamepad-default.json", &p, GIII_OK, why, sizeof(why));
    CHECK(strcmp(p.app, "dev.giiicon.examples.input") == 0);
    CHECK(p.nactions == 6 && p.nbind == 8 && p.naxes == 1);
    CHECK(p.bind[2].long_action == giii_input_profile_find_action(&p, "dash"));
    CHECK(p.bind[5].code == GIII_KEY(0x2C) && p.bind[5].device_class == GIII_DEV_KEYBOARD);
    load_profile("left-handed-touch.json", &p, GIII_OK, why, sizeof(why));
    CHECK(p.left_handed && p.follow_finger && p.device_class == GIII_DEV_SOFTPAD);
    load_profile("all-keys-one-action.json", &p, GIII_OK, why, sizeof(why));

    load_profile("invalid-home.json", &p, GIII_ERR_INVALID_ARG, why, sizeof(why));
    CHECK_CONTAINS(why, "HOME is reserved");
    load_profile("invalid-unknown-key.json", &p, GIII_ERR_INVALID_ARG, why, sizeof(why));
    CHECK_CONTAINS(why, "unknown key \"repeat_delay\"");
    load_profile("semantic-undeclared-action.json", &p, GIII_ERR_INVALID_ARG, why, sizeof(why));
    CHECK_CONTAINS(why, "not declared");
    CHECK(p.nbind == 0); /* a refused import leaves nothing half-filled */

    const char *bad[] = {
        "[]",
        "{\"schema\":2,\"name\":\"x\",\"actions\":[]}",
        "{\"schema\":1,\"name\":\"\",\"actions\":[]}",
        "{\"schema\":1,\"name\":\"x\",\"actions\":[\"A\"]}",
        "{\"schema\":1,\"name\":\"x\",\"actions\":[\"a\",\"a\"]}",
        ("{\"schema\":1,\"name\":\"x\",\"actions\":[\"a\"],\"bindings\":[{\"input\":\"key:0xff\","
         "\"action\":\"a\"}]}"),
        "{\"schema\":1,\"name\":\"x\",\"actions\":[\"a\"],\"bindings\":[{\"input\":\"a\"}]}",
        "{\"schema\":1,\"name\":\"x\",\"actions\":[\"a\"],\"rotation\":4}",
        "{\"schema\":1,\"name\":\"x\",\"actions\":[\"a\"],\"long_press_ms\":10}",
        "{\"schema\":1,\"name\":\"x\",\"actions\":[\"a\"],\"device\":\"power\"}",
        "{\"schema\":1,\"name\":\"x\",\"actions\":[\"a\"],\"axes\":[{\"axis\":\"lx\"}]}",
        "{\"schema\":1,\"name\":\"x\",\"actions\":[\"a\"],\"repeat\":{\"delay_ms\":10}}",
        "{\"schema\":1,\"name\":\"x\",\"name\":\"y\",\"actions\":[]}",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        why[0] = '\0';
        giii_err_t err = giii_input_profile_from_json(&p, bad[i], strlen(bad[i]), why, sizeof(why));
        if (err == GIII_OK || why[0] == '\0') {
            fprintf(stderr, "accepted or unexplained: %s\n", bad[i]);
        }
        CHECK(err != GIII_OK && why[0] != '\0');
    }

    char name[16];
    for (uint16_t c = 1; c <= GIII_KEY_LAST; c++) {
        if (giii_input_code_valid(c)) {
            CHECK(giii_input_code_from_name(giii_input_code_name(c, name, sizeof(name))) == c);
        }
    }
}

static void test_preview_confirm_undo(void)
{
    setup();
    uint8_t pad = connect(GIII_DEV_USB_HID, "pad");
    giii_input_set_focus(&s_r, APP1, "app.one");
    simple_profile(); /* A = jump(1) */
    giii_input_profile_t swapped = s_p;
    swapped.bind[0].code = GIII_BTN_B;
    swapped.bind[1].code = GIII_BTN_A; /* A = fire(2) */

    CHECK(giii_input_preview_profile(&s_r, &swapped, 10000000, NULL, 0) == GIII_OK);
    giii_input_button(&s_r, pad, GIII_BTN_A, true, 1);
    CHECK(giii_input_action_down(&s_r, 0, 2));
    /* not confirmed: reverts by itself, releasing what the preview mapping held */
    giii_input_tick(&s_r, s_fake.now_us + 10000000);
    CHECK(!giii_input_action_down(&s_r, 0, 2));
    giii_input_button(&s_r, pad, GIII_BTN_A, false, 2);
    giii_input_button(&s_r, pad, GIII_BTN_A, true, 3);
    CHECK(giii_input_action_down(&s_r, 0, 1));
    giii_input_button(&s_r, pad, GIII_BTN_A, false, 4);

    CHECK(giii_input_preview_profile(&s_r, &swapped, 10000000, NULL, 0) == GIII_OK);
    giii_input_confirm_profile(&s_r);
    giii_input_tick(&s_r, s_fake.now_us + 20000000);
    giii_input_button(&s_r, pad, GIII_BTN_A, true, 5);
    CHECK(giii_input_action_down(&s_r, 0, 2));
    giii_input_button(&s_r, pad, GIII_BTN_A, false, 6);
    CHECK(giii_input_undo_profile(&s_r) == GIII_OK);
    CHECK(giii_input_undo_profile(&s_r) == GIII_ERR_NOT_FOUND);
    giii_input_button(&s_r, pad, GIII_BTN_A, true, 7);
    CHECK(giii_input_action_down(&s_r, 0, 1));

    /* a new profile slot is removed again by undo */
    giii_input_profile_t other;
    giii_input_profile_init(&other, "other");
    snprintf(other.app, sizeof(other.app), "app.two");
    giii_input_profile_bind(&other, 0, GIII_BTN_X, "x", 0);
    CHECK(giii_input_set_profile(&s_r, &other, NULL, 0) == GIII_OK);
    CHECK(giii_input_profile_for(&s_r, "app.two", NULL) != NULL &&
          strcmp(giii_input_profile_for(&s_r, "app.two", NULL)->name, "other") == 0);
    CHECK(giii_input_undo_profile(&s_r) == GIII_OK);
    CHECK(strcmp(giii_input_profile_for(&s_r, "app.two", NULL)->name, "test") == 0);
}

static void test_profile_specificity(void)
{
    setup();
    giii_input_profile_t p;
    const char *names[] = {"default", "default-hid", "app", "app-hid", "app-vidpid"};
    for (int i = 0; i < 5; i++) {
        giii_input_profile_init(&p, names[i]);
        giii_input_profile_bind(&p, 0, GIII_BTN_A, "a", 0);
        if (i >= 2) {
            snprintf(p.app, sizeof(p.app), "app.one");
        }
        if (i == 1 || i == 3) {
            p.device_class = GIII_DEV_USB_HID;
        }
        if (i == 4) {
            p.vid = 0x1234;
            p.pid = 0x5678;
        }
        CHECK(giii_input_set_profile(&s_r, &p, NULL, 0) == GIII_OK);
    }
    giii_input_caps_t hid = {.cls = GIII_DEV_USB_HID};
    giii_input_caps_t pad = {.cls = GIII_DEV_USB_HID, .vid = 0x1234, .pid = 0x5678};
    giii_input_caps_t gpio = {.cls = GIII_DEV_GPIO};
    CHECK(strcmp(giii_input_profile_for(&s_r, "other", &gpio)->name, "default") == 0);
    CHECK(strcmp(giii_input_profile_for(&s_r, "other", &hid)->name, "default-hid") == 0);
    CHECK(strcmp(giii_input_profile_for(&s_r, "app.one", &gpio)->name, "app") == 0);
    CHECK(strcmp(giii_input_profile_for(&s_r, "app.one", &hid)->name, "app-hid") == 0);
    CHECK(strcmp(giii_input_profile_for(&s_r, "app.one", &pad)->name, "app-vidpid") == 0);
    giii_input_profile_init(&p, "sixth");
    snprintf(p.app, sizeof(p.app), "app.six");
    giii_input_profile_bind(&p, 0, GIII_BTN_A, "a", 0);
    CHECK(giii_input_set_profile(&s_r, &p, NULL, 0) == GIII_OK);
    snprintf(p.app, sizeof(p.app), "app.seven");
    char why[64];
    CHECK(giii_input_set_profile(&s_r, &p, why, sizeof(why)) == GIII_ERR_NO_SPACE);
    CHECK(giii_input_remove_profile(&s_r, "app.six", 0) == GIII_OK);
    CHECK(giii_input_set_profile(&s_r, &p, why, sizeof(why)) == GIII_OK);
}

/* --- text ------------------------------------------------------------------------------ */

static void test_text_input_and_secret_redaction(void)
{
    setup();
    uint8_t kb = 0;
    giii_input_caps_t caps = {.cls = GIII_DEV_KEYBOARD, .keyboard = true};
    CHECK(giii_input_connect(&s_r, &caps, &kb) == GIII_OK);
    giii_input_set_focus(&s_r, APP1, "app.one");
    CHECK(giii_input_text(&s_r, kb, "x", 1) == GIII_ERR_STATE); /* no session */
    CHECK(giii_input_text_begin(&s_r, APP1, true) == GIII_OK);
    CHECK(giii_input_text_begin(&s_r, APP2, false) == GIII_ERR_BUSY);
    clear_rec();
    CHECK(giii_input_text(&s_r, kb, "hunter2", 2) == GIII_OK);
    giii_input_button(&s_r, kb, GIII_KEY(0xE1), true, 3); /* shift */
    giii_input_button(&s_r, kb, GIII_KEY(0x04), true, 4); /* 'A' */
    giii_input_button(&s_r, kb, GIII_KEY(0x04), false, 5);
    giii_input_button(&s_r, kb, GIII_KEY(0xE1), false, 6);
    giii_input_button(&s_r, kb, GIII_KEY(0x1E), true, 7); /* '1' */
    CHECK(count(APP1, GIII_IN_TEXT, -1, -1) == 3);
    char line[128];
    for (int i = 0; i < s_nrec; i++) {
        if (s_rec[i].ev.kind == GIII_IN_TEXT) {
            CHECK(s_rec[i].ev.flags & GIII_INF_SECRET);
            giii_input_describe(&s_rec[i].ev, line, sizeof(line));
            CHECK(strstr(line, "hunter") == NULL);
            CHECK(strstr(line, "A\"") == NULL);
            CHECK_CONTAINS(line, "secret(");
        }
    }
    CHECK(strcmp(s_rec[0].ev.text, "hunter2") == 0);
    /* focus moved away: the session owner gets nothing while in the background */
    giii_input_set_focus(&s_r, APP2, "app.two");
    clear_rec();
    CHECK(giii_input_text(&s_r, kb, "leak", 8) == GIII_ERR_STATE);
    CHECK(s_nrec == 0);
    giii_input_set_focus(&s_r, APP1, "app.one");
    giii_input_text_end(&s_r, APP1);
    CHECK(giii_input_text_begin(&s_r, APP1, false) == GIII_OK);
    clear_rec();
    /* long UTF-8 text is split on character boundaries */
    CHECK(giii_input_text(&s_r, kb, "日本語の入力テストです", 9) == GIII_OK);
    char joined[64] = "";
    for (int i = 0; i < s_nrec; i++) {
        CHECK(strlen(s_rec[i].ev.text) < GIII_INPUT_TEXT_MAX);
        CHECK(((uint8_t)s_rec[i].ev.text[0] & 0xC0) != 0x80);
        strncat(joined, s_rec[i].ev.text, sizeof(joined) - strlen(joined) - 1);
    }
    CHECK(strcmp(joined, "日本語の入力テストです") == 0);
    giii_input_describe(&s_rec[0].ev, line, sizeof(line));
    CHECK_CONTAINS(line, "日本");
    giii_input_forget(&s_r, APP1);
    CHECK(s_r.text_owner == GIII_OWNER_NONE);
}

/* --- touch ----------------------------------------------------------------------------- */

static giii_touch_t s_touch;

static void touch_setup(bool softpad)
{
    setup();
    giii_touch_config_t cfg;
    giii_touch_default_config(&cfg);
    cfg.softpad = softpad;
    CHECK(giii_touch_init(&s_touch, &s_r, &cfg) == GIII_OK);
    giii_input_set_focus(&s_r, APP1, "app.one");
    giii_input_subscribe(&s_r, APP1, GIII_IN_MASK_ALL);
    clear_rec();
}

static void frame1(uint16_t x, uint16_t y, int64_t t)
{
    giii_touch_sample_t p = {x, y, 0};
    giii_touch_frame(&s_touch, &p, 1, t);
}

static void frame0(int64_t t)
{
    giii_touch_frame(&s_touch, NULL, 0, t);
}

static void test_touch_tap_long_swipe(void)
{
    touch_setup(false);
    CHECK(giii_input_device(&s_r, s_touch.dev_touch)->caps.touch_points == 2);
    frame1(100, 100, 0);
    frame1(103, 101, 50000);
    frame0(100000);
    CHECK(count(APP1, GIII_IN_POINTER, -1, -1) == 3);
    CHECK(count(APP1, GIII_IN_TOUCH, -1, -1) == 3);
    CHECK(count(APP1, GIII_IN_GESTURE, GIII_GESTURE_TAP, -1) == 1);
    clear_rec();
    frame1(100, 100, 1000000);
    giii_touch_tick(&s_touch, 1700000);
    frame0(1800000);
    CHECK(count(APP1, GIII_IN_GESTURE, GIII_GESTURE_LONG_PRESS, -1) == 1);
    CHECK(count(APP1, GIII_IN_GESTURE, GIII_GESTURE_TAP, -1) == 0);
    clear_rec();
    frame1(200, 100, 2000000);
    frame1(150, 105, 2100000);
    frame1(100, 110, 2200000);
    frame0(2300000);
    CHECK(count(APP1, GIII_IN_GESTURE, GIII_GESTURE_SWIPE_LEFT, -1) == 1);

    /* three fingers on a two-contact panel: the third is never invented */
    clear_rec();
    giii_touch_sample_t three[3] = {{10, 10, 0}, {50, 50, 1}, {90, 90, 2}};
    giii_touch_frame(&s_touch, three, 3, 3000000);
    CHECK(count(APP1, GIII_IN_TOUCH, -1, -1) == 2);
    CHECK(count(APP1, GIII_IN_POINTER, -1, -1) == 1);
    frame0(3100000);
}

static void test_touch_reserved_edge(void)
{
    touch_setup(false);
    /* swipe up from the bottom band: HOME, and the app saw nothing */
    frame1(160, 235, 0);
    frame1(160, 215, 50000);
    frame1(160, 190, 100000);
    frame0(150000);
    CHECK(s_home == 1);
    CHECK(count(APP1, -1, -1, -1) == 0);
    /* holding the band: emergency menu */
    frame1(20, 232, 1000000);
    giii_touch_tick(&s_touch, 2500000);
    CHECK(s_emergency == 0);
    giii_touch_tick(&s_touch, 3000000);
    CHECK(s_emergency == 1);
    frame0(3100000);
    /* a touch in the band that does neither stays reserved */
    frame1(300, 239, 4000000);
    frame0(4050000);
    CHECK(s_home == 1 && s_emergency == 1);
    CHECK(count(APP1, -1, -1, -1) == 0);

    /* the band follows the orientation */
    giii_touch_set_rotation(&s_touch, 1);
    int16_t w, h;
    giii_touch_screen_size(&s_touch, &w, &h);
    CHECK(w == 240 && h == 320);
    /* panel x=315 -> screen y=315 in rotation 1 (bottom band of the portrait screen) */
    frame1(315, 100, 5000000);
    frame1(290, 100, 5050000);
    frame1(260, 100, 5100000);
    frame0(5150000);
    CHECK(s_home == 2);
}

static void test_touch_rotation_mapping(void)
{
    int16_t x = 10, y = 20;
    giii_touch_rotate(1, 320, 240, &x, &y);
    CHECK(x == 219 && y == 10);
    x = 10;
    y = 20;
    giii_touch_rotate(2, 320, 240, &x, &y);
    CHECK(x == 309 && y == 219);
    x = 10;
    y = 20;
    giii_touch_rotate(3, 320, 240, &x, &y);
    CHECK(x == 20 && y == 309);
    for (uint8_t r = 0; r < 4; r++) {
        int16_t cx = 0, cy = 0;
        giii_touch_rotate(r, 320, 240, &cx, &cy);
        int16_t w = (r & 1) ? 240 : 320;
        int16_t h = (r & 1) ? 320 : 240;
        CHECK(cx >= 0 && cx < w && cy >= 0 && cy < h);
    }
}

static void test_softpad(void)
{
    touch_setup(true);
    giii_input_profile_t p;
    char why[96];
    load_profile("left-handed-touch.json", &p, GIII_OK, why, sizeof(why));
    p.left_handed = false;
    CHECK(giii_input_set_profile(&s_r, &p, NULL, 0) == GIII_OK);
    uint8_t up = giii_input_profile_find_action(&p, "up");
    uint8_t right = giii_input_profile_find_action(&p, "right");
    uint8_t ok = giii_input_profile_find_action(&p, "ok");
    clear_rec();
    /* D-pad at (8,100)-(128,220), centre (68,160) */
    frame1(68, 160, 0);
    CHECK(count(APP1, GIII_IN_BUTTON, -1, -1) == 0);
    frame1(68, 120, 10000); /* up */
    CHECK(giii_input_action_down(&s_r, 0, up));
    frame1(110, 120, 20000); /* up-right diagonal */
    CHECK(giii_input_action_down(&s_r, 0, up) && giii_input_action_down(&s_r, 0, right));
    frame1(120, 160, 30000); /* right only */
    CHECK(!giii_input_action_down(&s_r, 0, up) && giii_input_action_down(&s_r, 0, right));
    /* second finger on A while the D-pad is held */
    giii_touch_sample_t two[2] = {{120, 160, 0}, {284, 126, 1}};
    giii_touch_frame(&s_touch, two, 2, 40000);
    CHECK(giii_input_action_down(&s_r, 0, ok) && giii_input_action_down(&s_r, 0, right));
    frame0(50000);
    CHECK(!giii_input_action_down(&s_r, 0, ok) && !giii_input_action_down(&s_r, 0, right));
    CHECK(count(APP1, GIII_IN_POINTER, -1, -1) == 0); /* soft controls are not app touches */

    /* left-handed: the D-pad moves to the right side */
    giii_touch_config_t cfg = s_touch.cfg;
    cfg.left_handed = true;
    cfg.follow_finger = true;
    CHECK(giii_touch_configure(&s_touch, &cfg, why, sizeof(why)) == GIII_OK);
    clear_rec();
    frame1(250, 150, 100000); /* inside mirrored D-pad (192..312); follow finger: centre here */
    CHECK(count(APP1, GIII_IN_BUTTON, -1, -1) == 0);
    frame1(250, 120, 110000);
    CHECK(giii_input_action_down(&s_r, 0, up));
    frame0(120000);
    CHECK(!giii_input_action_down(&s_r, 0, up));

    /* a layout in the reserved band or overlapping is refused / replaced */
    cfg.controls[0].y = 200;
    CHECK(giii_touch_check_layout(&cfg, why, sizeof(why)) != GIII_OK);
    CHECK_CONTAINS(why, "reserved band");
    cfg.controls[0].y = 100;
    cfg.controls[1] = cfg.controls[0];
    cfg.controls[1].kind = GIII_SOFT_BUTTON;
    cfg.controls[1].code = GIII_BTN_HOME;
    CHECK(giii_touch_check_layout(&cfg, why, sizeof(why)) != GIII_OK);
    CHECK_CONTAINS(why, "never HOME");
    cfg.controls[1].code = GIII_BTN_A;
    CHECK(giii_touch_check_layout(&cfg, why, sizeof(why)) != GIII_OK);
    CHECK_CONTAINS(why, "overlap");
    CHECK(giii_touch_configure(&s_touch, &cfg, why, sizeof(why)) == GIII_ERR_INCOMPATIBLE);
    CHECK(giii_touch_check_layout(&s_touch.cfg, why, sizeof(why)) == GIII_OK);

    /* rotating keeps a usable layout (default for the portrait screen) */
    for (uint8_t r = 0; r < 4; r++) {
        giii_touch_set_rotation(&s_touch, r);
        CHECK(s_touch.cfg.rotation == r);
        CHECK(giii_touch_check_layout(&s_touch.cfg, why, sizeof(why)) == GIII_OK);
    }
}

static void test_touch_contact_does_not_follow_focus(void)
{
    touch_setup(false);
    giii_input_subscribe(&s_r, APP2, GIII_IN_MASK_ALL);
    frame1(100, 100, 0);
    giii_input_set_focus(&s_r, APP2, "app.two");
    CHECK(count(APP1, GIII_IN_POINTER, -1, -1) == 2); /* down + cancel */
    CHECK(s_rec[s_nrec - 1].ev.phase == GIII_PH_CANCEL);
    frame1(110, 100, 50000);
    giii_touch_tick(&s_touch, 900000);
    frame0(1000000);
    CHECK(count(APP2, -1, -1, -1) == 0);
    frame1(100, 100, 2000000);
    frame0(2050000);
    CHECK(count(APP2, GIII_IN_GESTURE, GIII_GESTURE_TAP, -1) == 1);
}

/* --- adapters ------------------------------------------------------------------------------ */

static void test_gpio_debounce(void)
{
    setup();
    giii_input_set_focus(&s_r, APP1, "app.one");
    const giii_gpio_map_t map[] = {{0, GIII_BTN_A}, {1, GIII_BTN_HOME}};
    giii_gpio_input_t g;
    CHECK(giii_gpio_input_init(&g, &s_r, "port b", map, 2, 20) == GIII_OK);
    clear_rec();
    giii_gpio_input_sample(&g, 1, 0);
    giii_gpio_input_sample(&g, 0, 5000); /* bounce */
    giii_gpio_input_sample(&g, 1, 10000);
    giii_gpio_input_sample(&g, 1, 25000);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 1) == 0);
    giii_gpio_input_sample(&g, 1, 30000);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 1) == 1);
    giii_gpio_input_sample(&g, 0, 40000);
    giii_gpio_input_sample(&g, 0, 61000);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 0) == 1);
    giii_gpio_input_sample(&g, 2, 100000);
    giii_gpio_input_sample(&g, 2, 130000);
    giii_gpio_input_sample(&g, 0, 140000);
    giii_gpio_input_sample(&g, 0, 170000);
    CHECK(s_home == 1);
    giii_gpio_input_sample(&g, 1, 200000);
    giii_gpio_input_sample(&g, 1, 230000);
    giii_gpio_input_close(&g);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 0) == 2); /* released on unplug */
    const giii_gpio_map_t badmap[] = {{40, GIII_BTN_A}};
    CHECK(giii_gpio_input_init(&g, &s_r, "x", badmap, 1, 20) == GIII_ERR_INVALID_ARG);
}

/* Pocket pad: OPTION (SELECT) held for 1 s is HOME, 2 s from the press is the emergency menu. */
static void test_gpio_hold_home(void)
{
    setup();
    giii_input_set_focus(&s_r, APP1, "app.one");
    const giii_gpio_map_t map[] = {{0, GIII_BTN_A}, {5, GIII_BTN_SELECT}};
    giii_gpio_input_t g;
    CHECK(giii_gpio_input_init(&g, &s_r, "pocket", map, 2, 20) == GIII_OK);
    CHECK(giii_gpio_input_hold_home(&g, GIII_BTN_B, 1000) == GIII_ERR_INVALID_ARG); /* not mapped */
    CHECK(giii_gpio_input_hold_home(&g, GIII_BTN_SELECT, 50) == GIII_ERR_INVALID_ARG);
    CHECK(giii_gpio_input_hold_home(&g, GIII_BTN_SELECT, 1000) == GIII_OK);
    clear_rec();
    const uint32_t opt = 1u << 5;
    int64_t t = 0;

    /* a short press is SELECT, nothing else */
    for (; t <= 300000; t += 10000) {
        giii_gpio_input_sample(&g, opt, t);
    }
    for (; t <= 400000; t += 10000) {
        giii_gpio_input_sample(&g, 0, t);
    }
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_SELECT, 1) == 1);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_SELECT, 0) == 1);
    CHECK(s_home == 0);

    /* held 1 s: the app sees SELECT released, HOME fires on let go */
    clear_rec();
    int64_t down = t;
    for (; t <= down + 1200000; t += 10000) {
        giii_gpio_input_sample(&g, opt, t);
        giii_input_tick(&s_r, t);
    }
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_SELECT, 1) == 1);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_SELECT, 0) == 1); /* neutral */
    CHECK(s_home == 0);
    for (int64_t up = t; t <= up + 100000; t += 10000) {
        giii_gpio_input_sample(&g, 0, t);
        giii_input_tick(&s_r, t);
    }
    CHECK(s_home == 1);
    CHECK(s_emergency == 0);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_SELECT, 0) == 1); /* no second release */

    /* held past 2 s from the press: emergency menu, and no HOME on let go */
    down = t;
    for (; t <= down + 2300000; t += 10000) {
        giii_gpio_input_sample(&g, opt, t);
        giii_input_tick(&s_r, t);
    }
    CHECK(s_emergency == 1);
    for (int64_t up = t; t <= up + 100000; t += 10000) {
        giii_gpio_input_sample(&g, 0, t);
        giii_input_tick(&s_r, t);
    }
    CHECK(s_home == 1);
    CHECK(s_emergency == 1);

    /* A still works afterwards, and unplugging mid-hold leaves HOME usable */
    clear_rec();
    for (int64_t s0 = t; t <= s0 + 50000; t += 10000) {
        giii_gpio_input_sample(&g, 1, t);
    }
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 1) == 1);
    for (int64_t s0 = t; t <= s0 + 1100000; t += 10000) {
        giii_gpio_input_sample(&g, 1 | opt, t);
    }
    giii_gpio_input_close(&g);
    giii_input_reserved(&s_r, GIII_RESERVED_HOME);
    CHECK(s_home >= 2);
}

/* Generic USB gamepad: 16 buttons, hat, X/Y/Z/Rz 8-bit. */
static const uint8_t k_gamepad_desc[] = {
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, /* Gamepad, Application */
    0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x10,
    0x81, 0x02, /* 16 buttons */
    0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, /* hat */
    0x75, 0x04, 0x95, 0x01, 0x81, 0x01, /* padding */
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75,
    0x08, 0x95, 0x04, 0x81, 0x02, /* X Y Z Rz */
    0xC0,
};

/* Boot keyboard plus a consumer-control collection with report ids. */
static const uint8_t k_keyboard_desc[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15,
    0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81,
    0x00, 0xC0, 0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02, 0x19, 0x00, 0x2A, 0x3C, 0x02,
    0x15, 0x00, 0x26, 0x3C, 0x02, 0x95, 0x01, 0x75, 0x10, 0x81, 0x00, 0xC0,
};

static void test_hid_parse_and_refusals(void)
{
    giii_hid_desc_t d;
    char why[96];
    CHECK(giii_hid_parse(k_gamepad_desc, sizeof(k_gamepad_desc), &d, why, sizeof(why)) == GIII_OK);
    CHECK(d.kind == GIII_HID_GAMEPAD && !d.report_ids);
    CHECK(d.buttons & (1u << GIII_BTN_A));
    CHECK((d.buttons & (1u << GIII_BTN_HOME)) == 0);
    CHECK(d.axes & (1u << GIII_AXIS_LX) && d.axes & (1u << GIII_AXIS_RY));
    giii_hid_state_t st;
    memset(&st, 0, sizeof(st));
    const uint8_t rep[] = {0x01, 0x00, 0x02, 0x00, 0x80, 0xFF, 0x80};
    CHECK(giii_hid_decode(&d, rep, sizeof(rep), &st) == GIII_OK);
    CHECK(st.buttons == 1 && st.hat == 2);
    CHECK(st.axes[GIII_AXIS_LX] == -32767 && st.axes[GIII_AXIS_LY] > 0 &&
          st.axes[GIII_AXIS_RX] == 32767);
    CHECK(giii_hid_decode(&d, rep, 3, &st) == GIII_ERR_CORRUPT); /* short report */

    CHECK(giii_hid_parse(k_keyboard_desc, sizeof(k_keyboard_desc), &d, why, sizeof(why)) ==
          GIII_OK);
    CHECK(d.kind == GIII_HID_KEYBOARD && d.report_ids);
    memset(&st, 0, sizeof(st));
    const uint8_t krep[] = {0x01, 0x02, 0x00, 0x04, 0x05, 0, 0, 0, 0};
    CHECK(giii_hid_decode(&d, krep, sizeof(krep), &st) == GIII_OK);
    CHECK(st.modifiers == 0x02 && st.keys[0] == 0x04 && st.keys[1] == 0x05);
    const uint8_t rollover[] = {0x01, 0x00, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01};
    CHECK(giii_hid_decode(&d, rollover, sizeof(rollover), &st) == GIII_OK);
    CHECK(st.keys[0] == 0x04); /* phantom state keeps the last valid keys */
    const uint8_t consumer[] = {0x02, 0xE9, 0x00};
    CHECK(giii_hid_decode(&d, consumer, sizeof(consumer), &st) == GIII_ERR_NOT_FOUND);

    const uint8_t vendor[] = {0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0x15, 0x00, 0x26, 0xFF,
                              0x00, 0x75, 0x08, 0x95, 0x40, 0x09, 0x01, 0x81, 0x02, 0xC0};
    CHECK(giii_hid_parse(vendor, sizeof(vendor), &d, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "vendor-defined");
    const uint8_t mouse[] = {0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00,
                             0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
                             0x95, 0x03, 0x75, 0x01, 0x81, 0x02, 0xC0, 0xC0};
    CHECK(giii_hid_parse(mouse, sizeof(mouse), &d, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "mouse");
    CHECK(giii_hid_parse(k_gamepad_desc, sizeof(k_gamepad_desc) - 1, &d, why, sizeof(why)) ==
          GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "unterminated");
    CHECK(giii_hid_parse(k_gamepad_desc, 21, &d, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    const uint8_t longitem[] = {0xFE, 0x01, 0x00, 0x00};
    CHECK(giii_hid_parse(longitem, sizeof(longitem), &d, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    const uint8_t huge[] = {0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x75, 0x08,
                            0x96, 0x00, 0x01, 0x09, 0x30, 0x81, 0x02, 0xC0};
    CHECK(giii_hid_parse(huge, sizeof(huge), &d, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);

    /* every truncation and every single-byte corruption terminates without overreading */
    for (size_t n = 0; n <= sizeof(k_gamepad_desc); n++) {
        (void)giii_hid_parse(k_gamepad_desc, n, &d, why, sizeof(why));
    }
    uint8_t buf[sizeof(k_keyboard_desc)];
    for (size_t i = 0; i < sizeof(buf); i++) {
        for (int v = 0; v < 256; v += 17) {
            memcpy(buf, k_keyboard_desc, sizeof(buf));
            buf[i] = (uint8_t)v;
            if (giii_hid_parse(buf, sizeof(buf), &d, why, sizeof(why)) == GIII_OK) {
                (void)giii_hid_decode(&d, krep, sizeof(krep), &st);
            }
        }
    }
}

static void test_hid_adapter(void)
{
    setup();
    giii_input_set_focus(&s_r, APP1, "app.one");
    giii_hid_input_t pad;
    char why[96];
    const uint8_t vendor[] = {0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0xC0};
    CHECK(giii_hid_input_open(&pad, &s_r, GIII_DEV_USB_HID, "odd", 1, 2, vendor, sizeof(vendor),
                              why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK(count(APP1, GIII_IN_DEVICE, -1, -1) == 0); /* refused devices never appear */
    CHECK(giii_hid_input_open(&pad, &s_r, GIII_DEV_USB_HID, "pad", 0x1234, 0x5678, k_gamepad_desc,
                              sizeof(k_gamepad_desc), why, sizeof(why)) == GIII_OK);
    clear_rec();
    const uint8_t center[] = {0x00, 0x00, 0x08, 0x80, 0x80, 0x80, 0x80};
    CHECK(giii_hid_input_report(&pad, center, sizeof(center), 1) == GIII_OK);
    const uint8_t a_up[] = {0x01, 0x00, 0x00, 0x80, 0x80, 0x80, 0x80};
    CHECK(giii_hid_input_report(&pad, a_up, sizeof(a_up), 2) == GIII_OK);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 1) == 1);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_UP, 1) == 1);
    giii_hid_input_close(&pad);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_A, 0) == 1);
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_BTN_UP, 0) == 1);

    giii_hid_input_t kb;
    CHECK(giii_hid_input_open(&kb, &s_r, GIII_DEV_BLE_HID, "keyboard", 0, 0, k_keyboard_desc,
                              sizeof(k_keyboard_desc), why, sizeof(why)) == GIII_OK);
    CHECK(giii_input_text_begin(&s_r, APP1, false) == GIII_OK);
    clear_rec();
    const uint8_t hi[] = {0x01, 0x02, 0x00, 0x0B, 0x00, 0, 0, 0, 0}; /* shift + h */
    const uint8_t none[] = {0x01, 0x00, 0x00, 0, 0, 0, 0, 0, 0};
    CHECK(giii_hid_input_report(&kb, hi, sizeof(hi), 3) == GIII_OK);
    CHECK(giii_hid_input_report(&kb, none, sizeof(none), 4) == GIII_OK);
    CHECK(count(APP1, GIII_IN_TEXT, -1, -1) == 1);
    for (int i = 0; i < s_nrec; i++) {
        if (s_rec[i].ev.kind == GIII_IN_TEXT) {
            CHECK(strcmp(s_rec[i].ev.text, "H") == 0);
        }
    }
    CHECK(count(APP1, GIII_IN_BUTTON, GIII_KEY(0x0B), 0) == 1);
    giii_hid_input_close(&kb);
}

/* --- invariants under random sequences ---------------------------------------------------- */

static uint32_t s_rng = 12345;
static uint32_t rnd(uint32_t n)
{
    s_rng = s_rng * 1103515245u + 12345u;
    return (s_rng >> 16) % n;
}

static void test_random_sequences_never_leave_input_stuck(void)
{
    for (int round = 0; round < 200; round++) {
        setup();
        load_profile("gamepad-default.json", &s_p, GIII_OK, (char[96]){0}, 96);
        s_p.app[0] = '\0';
        giii_input_set_profile(&s_r, &s_p, NULL, 0);
        uint8_t devs[3] = {connect(GIII_DEV_USB_HID, "a"), connect(GIII_DEV_GPIO, "b"),
                           connect(GIII_DEV_BLE_HID, "c")};
        bool alive[3] = {true, true, true};
        giii_owner_t owners[3] = {APP1, APP2, SHELL};
        int64_t t = 0;
        for (int step = 0; step < 300; step++) {
            t += 7000;
            int d = (int)rnd(3);
            switch (rnd(9)) {
            case 0:
            case 1:
            case 2:
                if (alive[d]) {
                    uint16_t code = (uint16_t)(GIII_BTN_UP + rnd(GIII_BTN_START));
                    if (rnd(40) == 0) {
                        code = GIII_BTN_HOME;
                    }
                    giii_input_button(&s_r, devs[d], code, rnd(2) == 0, t);
                }
                break;
            case 3:
                if (alive[d]) {
                    giii_input_axis(&s_r, devs[d], GIII_AXIS_LX, (int32_t)rnd(65535) - 32767, t);
                }
                break;
            case 4:
                giii_input_set_focus(&s_r, owners[rnd(3)], rnd(2) ? "a" : "b");
                break;
            case 5:
                if (rnd(2)) {
                    giii_input_capture(&s_r, OVERLAY);
                } else {
                    giii_input_release_capture(&s_r, OVERLAY);
                }
                break;
            case 6:
                if (alive[d] && rnd(4) == 0) {
                    giii_input_disconnect(&s_r, devs[d]);
                    alive[d] = false;
                } else if (!alive[d]) {
                    devs[d] = connect(GIII_DEV_USB_HID, "again");
                    alive[d] = true;
                }
                break;
            case 7:
                giii_input_tick(&s_r, t);
                break;
            default:
                if (rnd(5) == 0) {
                    giii_input_preview_profile(&s_r, &s_p, 20000, NULL, 0);
                } else if (rnd(5) == 0) {
                    giii_input_undo_profile(&s_r);
                }
                break;
            }
        }
        for (int d = 0; d < 3; d++) {
            if (alive[d]) {
                giii_input_disconnect(&s_r, devs[d]);
            }
        }
        /* every owner saw every press released, and no action is left down */
        for (int o = 0; o < 4; o++) {
            giii_owner_t who = o < 3 ? owners[o] : OVERLAY;
            for (uint16_t c = GIII_BTN_UP; c <= GIII_BTN_START; c++) {
                for (uint8_t dv = 1; dv <= GIII_INPUT_MAX_DEVICES; dv++) {
                    int down = 0;
                    for (int i = 0; i < s_nrec; i++) {
                        const giii_input_event_t *e = &s_rec[i].ev;
                        if (s_rec[i].to == who && e->kind == GIII_IN_BUTTON && e->code == c &&
                            e->device == dv && !(e->flags & GIII_INF_REPEAT)) {
                            down += e->value ? 1 : -1;
                        }
                    }
                    if (s_nrec < MAX_REC && down != 0) {
                        fprintf(stderr, "round %d owner %u code %u dev %u: %d\n", round, who, c, dv,
                                down);
                    }
                    CHECK(s_nrec >= MAX_REC || down == 0);
                }
            }
        }
        for (uint8_t pl = 0; pl < GIII_INPUT_MAX_PLAYERS; pl++) {
            for (uint8_t a = 1; a <= GIII_INPUT_MAX_ACTIONS; a++) {
                CHECK(!giii_input_action_down(&s_r, pl, a));
            }
        }
        for (int i = 0; i < GIII_INPUT_MAX_HELD; i++) {
            CHECK(!s_r.held[i].used);
        }
    }
}

int main(void)
{
    RUN(test_home_is_reserved_and_never_delivered);
    RUN(test_home_hold_opens_emergency_menu);
    RUN(test_home_neutralises_the_foreground_app);
    RUN(test_focus_change_releases_and_suppresses);
    RUN(test_background_apps_get_nothing);
    RUN(test_capture_overlay_and_default_profile);
    RUN(test_disconnect_returns_to_neutral);
    RUN(test_players_and_duplicate_keys);
    RUN(test_repeat_and_long_press);
    RUN(test_dead_zone_and_axis_actions);
    RUN(test_profile_import_and_validation);
    RUN(test_preview_confirm_undo);
    RUN(test_profile_specificity);
    RUN(test_text_input_and_secret_redaction);
    RUN(test_touch_tap_long_swipe);
    RUN(test_touch_reserved_edge);
    RUN(test_touch_rotation_mapping);
    RUN(test_softpad);
    RUN(test_touch_contact_does_not_follow_focus);
    RUN(test_gpio_debounce);
    RUN(test_gpio_hold_home);
    RUN(test_hid_parse_and_refusals);
    RUN(test_hid_adapter);
    RUN(test_random_sequences_never_leave_input_stuck);
    TEST_EXIT();
}
