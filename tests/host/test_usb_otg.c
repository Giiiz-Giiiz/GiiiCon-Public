/* USB OTG modes (#21): plans, descriptors, the mode state machine, leases, HID and MIDI. */
#include <stdio.h>
#include <string.h>

#include "giii/core/supervisor.h"
#include "giii/input/adapters.h"
#include "giii/shell/shell.h"
#include "giii/usb/otg.h"
#include "giii_test.h"

/* --- configuration descriptors as the firmware sends them (TinyUSB macros, written out) ---------
 */

#define CDC_IFACES                                                                                 \
    8, 0x0B, 0, 2, 0x02, 0x02, 0x00, 0,                    /* IAD */                               \
        9, 0x04, 0, 0, 1, 0x02, 0x02, 0x00, 4,             /* CDC control */                       \
        5, 0x24, 0x00, 0x20, 0x01, 5, 0x24, 0x01, 0x00, 1, /* header, call management */           \
        4, 0x24, 0x02, 0x02, 5, 0x24, 0x06, 0, 1,          /* ACM, union */                        \
        7, 0x05, 0x81, 0x03, 8, 0, 16,                     /* notification IN */                   \
        9, 0x04, 1, 0, 2, 0x0A, 0x00, 0x00, 0,             /* CDC data */                          \
        7, 0x05, 0x02, 0x02, 64, 0, 0, 7, 0x05, 0x82, 0x02, 64, 0, 0

static const uint8_t k_sync[] = {9,    0x02, 98,   0,    3,  1,    0,    0x80, 250,  CDC_IFACES,
                                 9,    0x04, 2,    0,    2,  0x08, 0x06, 0x50, 5, /* MSC */
                                 7,    0x05, 0x03, 0x02, 64, 0,    0,    7,    0x05, 0x83,
                                 0x02, 64,   0,    0};

static const uint8_t k_controller[] = {
    9,    0x02, 100,  0,    3,    1, 0,    0x80, 250, CDC_IFACES, 9,    0x04, 2,    0,  1, 0x03,
    0x00, 0x00, 0, /* HID */
    9,    0x21, 0x11, 0x01, 0x00, 1, 0x22, 133,  0,   7,          0x05, 0x83, 0x03, 16, 0, 1};

static const uint8_t k_midi[] = {
    9,    0x02, 148,  0,    4,    1,    0,    0x80, 250,  CDC_IFACES, 9,    0x04,
    2,    0,    0,    0x01, 0x01, 0x00, 0, /* audio control */
    9,    0x24, 0x01, 0x00, 0x01, 9,    0,    1,    3,    9,          0x04, 3,
    0,    2,    0x01, 0x03, 0x00, 0, /* MIDI streaming */
    7,    0x24, 0x01, 0x00, 0x01, 0x25, 0x00, 6,    0x24, 0x02,       0x01, 0x01,
    0,    9,    0x24, 0x03, 0x01, 0x02, 1,    0x01, 1,    0,          7,    0x05,
    0x04, 0x02, 64,   0,    0,    5,    0x25, 0x01, 1,    0x01,       7,    0x05,
    0x84, 0x02, 64,   0,    0,    5,    0x25, 0x01, 1,    0x02};

static void test_plans_and_descriptors(void)
{
    giii_usb_caps_t caps;
    giii_usb_caps_esp32s3(&caps);
    char why[160];
    for (uint8_t m = 0; m < GIII_USB_MODE_COUNT; m++) {
        giii_usb_plan_t p;
        giii_usb_plan_for(m, &p);
        CHECK(giii_usb_plan_check(&p, &caps, why, sizeof(why)) == GIII_OK);
    }
    /* every class at once never fits */
    giii_usb_plan_t all = {.n = 4,
                           .f = {{GIII_USB_FN_CDC, 2, 1, 1},
                                 {GIII_USB_FN_MSC, 1, 1, 0},
                                 {GIII_USB_FN_HID, 1, 0, 16},
                                 {GIII_USB_FN_MIDI, 1, 1, 0}}};
    CHECK(giii_usb_plan_check(&all, &caps, why, sizeof(why)) == GIII_ERR_QUOTA);
    CHECK(strstr(why, "CDC+MSC+HID+MIDI") != NULL);
    giii_usb_plan_t iso = {.n = 1, .f = {{GIII_USB_FN_VENDOR, 1, 1, 1400}}};
    CHECK(giii_usb_plan_check(&iso, &caps, why, sizeof(why)) == GIII_ERR_QUOTA);

    /* the firmware's descriptors check out, and say what they enumerate */
    giii_usb_plan_t p;
    CHECK(giii_usb_desc_check(k_sync, sizeof(k_sync), &caps, &p, why, sizeof(why)) == GIII_OK);
    CHECK(p.n == 2 && p.f[0].fn == GIII_USB_FN_CDC && p.f[0].ep_in == 2 && p.f[1].ep_out == 1);
    CHECK(giii_usb_desc_check(k_controller, sizeof(k_controller), &caps, &p, why, sizeof(why)) ==
          GIII_OK);
    CHECK(p.n == 2 && p.f[1].fn == GIII_USB_FN_HID && p.f[1].periodic == 16);
    CHECK(giii_usb_desc_check(k_midi, sizeof(k_midi), &caps, &p, why, sizeof(why)) == GIII_OK);
    CHECK(p.n == 2 && p.f[1].fn == GIII_USB_FN_MIDI && p.f[1].ep_in == 1);

    /* broken ones are refused with the reason */
    uint8_t d[sizeof(k_sync)];
    memcpy(d, k_sync, sizeof(d));
    d[2] = 99; /* wTotalLength */
    CHECK(giii_usb_desc_check(d, sizeof(d), &caps, NULL, why, sizeof(why)) == GIII_ERR_CORRUPT);
    memcpy(d, k_sync, sizeof(d));
    d[4] = 4; /* bNumInterfaces */
    CHECK(giii_usb_desc_check(d, sizeof(d), &caps, NULL, why, sizeof(why)) == GIII_ERR_CORRUPT);
    memcpy(d, k_sync, sizeof(d));
    d[sizeof(d) - 5] = 0x82; /* MSC IN reuses the CDC data IN address */
    CHECK(giii_usb_desc_check(d, sizeof(d), &caps, NULL, why, sizeof(why)) == GIII_ERR_CORRUPT &&
          strstr(why, "twice") != NULL);
    memcpy(d, k_sync, sizeof(d));
    d[sizeof(d) - 3] = 100; /* bulk of 100 bytes */
    CHECK(giii_usb_desc_check(d, sizeof(d), &caps, NULL, why, sizeof(why)) == GIII_ERR_CORRUPT);
    memcpy(d, k_sync, sizeof(d));
    d[sizeof(d) - 7] = 30; /* a descriptor running past the end */
    CHECK(giii_usb_desc_check(d, sizeof(d), &caps, NULL, why, sizeof(why)) == GIII_ERR_CORRUPT);
    CHECK(giii_usb_desc_check(d, 5, &caps, NULL, why, sizeof(why)) == GIII_ERR_CORRUPT);
}

/* --- the state machine --------------------------------------------------------------------------
 */

static struct {
    int quiesce_again; /* answer AGAIN this many times */
    giii_err_t quiesce_err;
    giii_err_t apply_err;
    uint8_t applied[16];
    int napplied;
    uint8_t changed_to;
    int revoked;
    uint32_t revoked_owner;
} f;

static giii_err_t quiesce(void *ctx, uint8_t from, char *why, size_t n)
{
    (void)ctx;
    (void)from;
    if (f.quiesce_again > 0) {
        f.quiesce_again--;
        return GIII_ERR_AGAIN;
    }
    if (f.quiesce_err != GIII_OK) {
        (void)snprintf(why, n, "the PC holds the volume");
    }
    return f.quiesce_err;
}

static giii_err_t apply(void *ctx, uint8_t mode, char *why, size_t n)
{
    (void)ctx;
    if (f.napplied < 16) {
        f.applied[f.napplied++] = mode;
    }
    if (mode != GIII_USB_MODE_CHARGE && f.apply_err != GIII_OK) {
        (void)snprintf(why, n, "stack did not start");
        return f.apply_err;
    }
    return GIII_OK;
}

static void revoked(void *ctx, uint32_t owner, uint8_t kind)
{
    (void)ctx;
    (void)kind;
    f.revoked++;
    f.revoked_owner = owner;
}

static void changed(void *ctx, uint8_t mode, const char *why)
{
    (void)ctx;
    (void)why;
    f.changed_to = mode;
}

static const giii_usb_otg_ops_t ops = {quiesce, apply, revoked, changed, NULL};

static void board(giii_usb_board_t *b, bool otg)
{
    memset(b, 0, sizeof(*b));
    b->otg = otg;
    b->host = otg;
    b->host_power = otg;
    b->host_budget_ma = 500;
    giii_usb_caps_esp32s3(&b->caps);
}

static void test_mode_switching(void)
{
    static giii_usb_otg_t o;
    giii_usb_board_t b;
    char why[160];
    memset(&f, 0, sizeof(f));

    /* a JTAG build: only charge */
    board(&b, false);
    giii_usb_otg_init(&o, &ops, &b);
    CHECK(giii_usb_otg_request(&o, GIII_USB_MODE_CONTROLLER, 0, why, sizeof(why)) ==
          GIII_ERR_UNSUPPORTED);
    CHECK(strstr(why, "Serial/JTAG") != NULL);

    board(&b, true);
    giii_usb_otg_init(&o, &ops, &b);
    CHECK(o.mode == GIII_USB_MODE_CHARGE);
    /* switching waits for the current use to stop */
    f.quiesce_again = 2;
    CHECK(giii_usb_otg_request(&o, GIII_USB_MODE_SYNC, 0, why, sizeof(why)) == GIII_OK);
    CHECK(o.phase == GIII_USB_PH_QUIESCE && o.mode == GIII_USB_MODE_CHARGE);
    CHECK(giii_usb_otg_request(&o, GIII_USB_MODE_MIDI, 0, why, sizeof(why)) == GIII_ERR_BUSY);
    CHECK(!giii_usb_otg_sleep_ok(&o, why, sizeof(why))); /* no sleep in the middle */
    giii_usb_otg_tick(&o, 1000);
    giii_usb_otg_tick(&o, 2000);
    CHECK(o.mode == GIII_USB_MODE_SYNC && o.phase == GIII_USB_PH_IDLE &&
          f.changed_to == GIII_USB_MODE_SYNC);
    /* something that refuses to stop keeps the mode as it is */
    f.quiesce_err = GIII_ERR_BUSY;
    CHECK(giii_usb_otg_request(&o, GIII_USB_MODE_CONTROLLER, 3000, why, sizeof(why)) == GIII_OK);
    CHECK(o.mode == GIII_USB_MODE_SYNC && o.phase == GIII_USB_PH_IDLE &&
          strstr(o.why, "holds the volume") != NULL);
    f.quiesce_err = GIII_OK;
    /* something that never stops: CHARGE after the timeout, never half-configured */
    f.quiesce_again = 1000;
    CHECK(giii_usb_otg_request(&o, GIII_USB_MODE_CONTROLLER, 0, why, sizeof(why)) == GIII_OK);
    giii_usb_otg_tick(&o, GIII_USB_QUIESCE_US + 1);
    CHECK(o.mode == GIII_USB_MODE_CHARGE && f.applied[f.napplied - 1] == GIII_USB_MODE_CHARGE);
    f.quiesce_again = 0;
    /* a stack that fails to start: CHARGE */
    f.apply_err = GIII_ERR_IO;
    CHECK(giii_usb_otg_request(&o, GIII_USB_MODE_MIDI, 0, why, sizeof(why)) == GIII_OK);
    CHECK(o.mode == GIII_USB_MODE_CHARGE && strstr(o.why, "stack did not start") != NULL);
    f.apply_err = GIII_OK;

    /* host mode: never while something powers the port (host / device mixed up) */
    giii_usb_otg_vbus(&o, true, 0);
    CHECK(giii_usb_otg_request(&o, GIII_USB_MODE_HOST, 0, why, sizeof(why)) == GIII_ERR_BUSY);
    giii_usb_otg_vbus(&o, false, 0);
    CHECK(giii_usb_otg_request(&o, GIII_USB_MODE_HOST, 0, why, sizeof(why)) == GIII_OK &&
          o.mode == GIII_USB_MODE_HOST);
    /* devices: supported classes, the power budget, others as extensible errors */
    CHECK(giii_usb_otg_attach(&o, 0x03, 100, why, sizeof(why)) == GIII_OK && o.dev_attached);
    CHECK(!giii_usb_otg_sleep_ok(&o, why, sizeof(why)));
    giii_usb_otg_detach(&o);
    CHECK(giii_usb_otg_attach(&o, 0x03, 900, why, sizeof(why)) == GIII_ERR_QUOTA);
    CHECK(giii_usb_otg_attach(&o, 0x0E, 100, why, sizeof(why)) == GIII_ERR_UNSUPPORTED &&
          strstr(why, "video") != NULL);
    CHECK(giii_usb_otg_attach(&o, 0x08, 100, why, sizeof(why)) == GIII_ERR_UNSUPPORTED &&
          strstr(why, "mass storage") != NULL);
    /* a PC plugged in while we power the port: 5 V off at once */
    int before = f.napplied;
    giii_usb_otg_vbus(&o, true, 0);
    CHECK(o.mode == GIII_USB_MODE_CHARGE && f.napplied == before + 1 &&
          f.applied[before] == GIII_USB_MODE_CHARGE);
    giii_usb_otg_vbus(&o, false, 0);
    CHECK(giii_usb_otg_attach(&o, 0x03, 100, why, sizeof(why)) == GIII_ERR_STATE);
    CHECK(giii_usb_otg_request(&o, 9, 0, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK(giii_usb_mode_find("midi") == GIII_USB_MODE_MIDI && giii_usb_mode_find("x") < 0);
}

static void test_output_leases(void)
{
    static giii_usb_otg_t o;
    giii_usb_board_t b;
    char why[160];
    memset(&f, 0, sizeof(f));
    board(&b, true);
    giii_usb_otg_init(&o, &ops, &b);
    uint32_t perm = GIII_PERM_HID_OUTPUT;
    /* not in controller mode: refused, and the reason says where the owner turns it on */
    CHECK(giii_usb_otg_lease(&o, 3, GIII_USB_LEASE_HID, perm, true, why, sizeof(why)) ==
          GIII_ERR_STATE);
    CHECK(strstr(why, "Settings > USB") != NULL);
    CHECK(giii_usb_otg_request(&o, GIII_USB_MODE_CONTROLLER, 0, why, sizeof(why)) == GIII_OK);
    CHECK(giii_usb_otg_lease(&o, 3, GIII_USB_LEASE_HID, 0, true, why, sizeof(why)) ==
          GIII_ERR_DENIED); /* no permission */
    CHECK(giii_usb_otg_lease(&o, 3, GIII_USB_LEASE_HID, perm, false, why, sizeof(why)) ==
          GIII_ERR_DENIED); /* not on screen */
    CHECK(giii_usb_otg_lease(&o, 3, GIII_USB_LEASE_MIDI, perm, true, why, sizeof(why)) ==
          GIII_ERR_STATE); /* wrong mode */
    CHECK(giii_usb_otg_lease(&o, 3, GIII_USB_LEASE_HID, perm, true, why, sizeof(why)) == GIII_OK);
    CHECK(giii_usb_otg_lease(&o, 4, GIII_USB_LEASE_HID, perm, true, why, sizeof(why)) ==
          GIII_ERR_BUSY);
    CHECK(giii_usb_otg_sending(&o) == 3); /* the indicator */
    /* nothing goes out before a PC enumerated us */
    CHECK(!giii_usb_otg_may_send(&o, 3, GIII_USB_LEASE_HID));
    giii_usb_otg_host_seen(&o, true);
    CHECK(giii_usb_otg_may_send(&o, 3, GIII_USB_LEASE_HID));
    CHECK(!giii_usb_otg_may_send(&o, 4, GIII_USB_LEASE_HID));
    /* another app in front: the lease ends */
    giii_usb_otg_foreground(&o, 4);
    CHECK(f.revoked == 1 && f.revoked_owner == 3 && giii_usb_otg_sending(&o) == GIII_USB_NO_OWNER);
    /* the cable pulled mid-use */
    CHECK(giii_usb_otg_lease(&o, 4, GIII_USB_LEASE_HID, perm, true, why, sizeof(why)) == GIII_OK);
    giii_usb_otg_vbus(&o, false, 0);
    CHECK(f.revoked == 2 && !giii_usb_otg_may_send(&o, 4, GIII_USB_LEASE_HID));
    /* a mode change ends it too */
    CHECK(giii_usb_otg_lease(&o, 4, GIII_USB_LEASE_HID, perm, true, why, sizeof(why)) == GIII_OK);
    CHECK(giii_usb_otg_request(&o, GIII_USB_MODE_MIDI, 0, why, sizeof(why)) == GIII_OK);
    CHECK(f.revoked == 3 && o.mode == GIII_USB_MODE_MIDI);
    CHECK(giii_usb_otg_lease(&o, 4, GIII_USB_LEASE_MIDI, perm, true, why, sizeof(why)) == GIII_OK);
    giii_usb_otg_release(&o, 4);
    CHECK(f.revoked == 4 && giii_usb_otg_sending(&o) == GIII_USB_NO_OWNER);
}

/* --- HID and MIDI
 * ----------------------------------------------------------------------------------- */

static void test_hid_gamepad_round_trip(void)
{
    size_t n;
    const uint8_t *d = giii_usb_hid_descriptor(&n);
    static giii_hid_desc_t hd;
    char why[128];
    /* the OS's own HID parser (the one external controllers go through) reads our gamepad */
    CHECK(giii_hid_parse(d, n, &hd, why, sizeof(why)) == GIII_OK);
    CHECK(hd.kind == GIII_HID_GAMEPAD && hd.report_ids);
    giii_usb_pad_t pad = {.buttons = 0x0005, .hat = 2, .x = 127, .y = -128, .z = 0, .rz = 0};
    uint8_t rep[GIII_USB_PAD_REPORT_LEN];
    giii_usb_pad_pack(&pad, rep);
    CHECK(rep[0] == GIII_USB_PAD_REPORT_ID && rep[1] == 0x05 && rep[3] == 2 &&
          (int8_t)rep[5] == -127);
    /* Decoder merges report IDs into the previous device state. Start centred. */
    giii_hid_state_t st = {.hat = -1};
    CHECK(giii_hid_decode(&hd, rep, sizeof(rep), &st) == GIII_OK);
    CHECK(st.buttons == 0x0005 && st.hat == 2);
    CHECK(st.axes[GIII_AXIS_LX] > 30000 && st.axes[GIII_AXIS_LY] < -30000);
    pad.hat = -1;
    giii_usb_pad_pack(&pad, rep);
    CHECK(giii_hid_decode(&hd, rep, sizeof(rep), &st) == GIII_OK && st.hat == -1);
    uint8_t keys[6] = {0x04, 0x05, 0xFF, 0, 0, 0};
    uint8_t kb[GIII_USB_KBD_REPORT_LEN];
    giii_usb_kbd_pack(0x02, keys, kb);
    CHECK(kb[0] == GIII_USB_KBD_REPORT_ID && kb[1] == 0x02 && kb[3] == 0x04 && kb[5] == 0);
}

static void test_midi_packets(void)
{
    uint8_t pkt[4];
    giii_midi_msg_t m;
    const uint8_t on[] = {0x91, 60, 100};
    CHECK(giii_midi_pack(0, on, 3, pkt) == GIII_OK && pkt[0] == 0x09 && pkt[1] == 0x91);
    CHECK(giii_midi_unpack(pkt, &m) && m.status == 0x91 && m.data[0] == 60 && m.len == 3);
    const uint8_t pc[] = {0xC2, 5};
    CHECK(giii_midi_pack(1, pc, 2, pkt) == GIII_OK && pkt[0] == 0x1C);
    CHECK(giii_midi_unpack(pkt, &m) && m.len == 2 && m.cable == 1);
    const uint8_t clock[] = {0xF8};
    CHECK(giii_midi_pack(0, clock, 1, pkt) == GIII_OK && pkt[0] == 0x0F);
    const uint8_t spp[] = {0xF2, 1, 2};
    CHECK(giii_midi_pack(0, spp, 3, pkt) == GIII_OK && giii_midi_unpack(pkt, &m) && m.len == 3);
    /* refused: running status, wrong length, data with the top bit, SysEx, undefined */
    const uint8_t data_only[] = {60, 100};
    CHECK(giii_midi_pack(0, data_only, 2, pkt) == GIII_ERR_INVALID_ARG);
    CHECK(giii_midi_pack(0, on, 2, pkt) == GIII_ERR_INVALID_ARG);
    const uint8_t badd[] = {0x91, 0x80, 1};
    CHECK(giii_midi_pack(0, badd, 3, pkt) == GIII_ERR_INVALID_ARG);
    const uint8_t sx[] = {0xF0, 0x7E, 0x00};
    CHECK(giii_midi_pack(0, sx, 3, pkt) == GIII_ERR_UNSUPPORTED);
    const uint8_t undef[] = {0xFD};
    CHECK(giii_midi_pack(0, undef, 1, pkt) == GIII_ERR_UNSUPPORTED);
    CHECK(giii_midi_pack(16, on, 3, pkt) == GIII_ERR_INVALID_ARG);
    /* from a device: mismatched CIN, SysEx and reserved packets are skipped */
    const uint8_t mism[4] = {0x09, 0x81, 60, 0};
    const uint8_t sysex[4] = {0x04, 0xF0, 0x7E, 0x00};
    const uint8_t resv[4] = {0x00, 0x90, 1, 1};
    const uint8_t hi[4] = {0x09, 0x90, 0x90, 1};
    const uint8_t undef_rt[4] = {0x0F, 0xFD, 0, 0};
    CHECK(!giii_midi_unpack(undef_rt, &m));
    CHECK(!giii_midi_unpack(mism, &m) && !giii_midi_unpack(sysex, &m) &&
          !giii_midi_unpack(resv, &m) && !giii_midi_unpack(hi, &m));
}

/* --- Settings > USB -----------------------------------------------------------------------------
 */

static giii_usb_otg_t sh_otg;
static int mode_calls;

static void sh_status(void *ctx, giii_sh_status_t *out)
{
    (void)ctx;
    memset(out, 0, sizeof(*out));
    out->battery = 80;
    out->usb_mode = sh_otg.mode;
    out->usb_modes = 0x1F;
    out->usb_sending = giii_usb_otg_sending(&sh_otg) != GIII_USB_NO_OWNER;
}

static int sh_usb_mode(void *ctx, uint8_t mode)
{
    (void)ctx;
    char why[128];
    mode_calls++;
    return giii_usb_otg_request(&sh_otg, mode, 0, why, sizeof(why));
}

static bool sh_load(void *ctx, const char *key, void *buf, size_t len)
{
    (void)ctx;
    giii_shell_prefs_t p = {
        .lang = GIII_LANG_EN, .scale = 1, .volume = 60, .brightness = 70, .first_run_done = true};
    if (strcmp(key, "shell.prefs") != 0 || len != sizeof(p)) {
        return false;
    }
    memcpy(buf, &p, len);
    return true;
}

static bool sh_tap(giii_shell_t *sh, const char *text)
{
    int16_t x, y;
    (void)giii_shell_render(sh);
    if (!giii_shell_find(sh, text, 0, &x, &y)) {
        fprintf(stderr, "  no \"%s\"\n", text);
        return false;
    }
    giii_input_event_t e = {.kind = GIII_IN_TOUCH, .phase = GIII_PH_DOWN, .x = x, .y = y};
    giii_shell_input(sh, &e);
    e.phase = GIII_PH_UP;
    giii_shell_input(sh, &e);
    giii_shell_tick(sh, 1000000);
    return true;
}

static bool row(giii_shell_t *sh, const char *text, const char *value)
{
    const giii_shell_row_t *rows;
    size_t n = giii_shell_rows(sh, &rows);
    for (size_t i = 0; i < n; i++) {
        if (strstr(rows[i].title, text) != NULL &&
            (value == NULL || strcmp(rows[i].value, value) == 0)) {
            return true;
        }
    }
    return false;
}

static void test_settings_usb(void)
{
    memset(&f, 0, sizeof(f));
    giii_usb_board_t b;
    board(&b, true);
    giii_usb_otg_init(&sh_otg, &ops, &b);
    static uint16_t px[320 * 240];
    giii_canvas_t screen;
    giii_canvas_init(&screen, px, 320, 240, 320);
    giii_shell_ops_t so = {.status = sh_status, .usb_mode = sh_usb_mode, .load = sh_load};
    giii_shell_t *sh = giii_shell_create(&so, &screen);
    CHECK(sh != NULL);
    CHECK(sh_tap(sh, "Settings") && sh_tap(sh, "USB"));
    CHECK(row(sh, "Charge only", "In use"));
    CHECK(sh_tap(sh, "Be a PC controller") && mode_calls == 1);
    CHECK(sh_otg.mode == GIII_USB_MODE_CONTROLLER && row(sh, "Be a PC controller", "In use"));
    CHECK(!row(sh, "Connect as a USB drive", NULL)); /* the drive is a sync-mode thing */
    /* an app sends: the screen says so */
    char why[64];
    CHECK(giii_usb_otg_lease(&sh_otg, 5, GIII_USB_LEASE_HID, GIII_PERM_HID_OUTPUT, true, why,
                             sizeof(why)) == GIII_OK);
    giii_shell_tick(sh, 2000000);
    CHECK(row(sh, "sending input to the PC", NULL));
    /* host mode refused while a PC powers the port: the reason is shown as a note */
    giii_usb_otg_vbus(&sh_otg, true, 0);
    CHECK(sh_tap(sh, "Connect a USB device") && sh_otg.mode == GIII_USB_MODE_CONTROLLER);
    const giii_shell_note_t *notes;
    CHECK(giii_shell_notes(sh, &notes) >= 1);
    giii_shell_destroy(sh);
}

int main(void)
{
    RUN(test_plans_and_descriptors);
    RUN(test_mode_switching);
    RUN(test_output_leases);
    RUN(test_hid_gamepad_round_trip);
    RUN(test_midi_packets);
    RUN(test_settings_usb);
    TEST_EXIT();
}
