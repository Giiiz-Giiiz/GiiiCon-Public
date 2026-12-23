#include "otg_glue.h"

#include <stdio.h>
#include <string.h>

#include "bus_glue.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "giii/hal/drivers.h"
#include "giii/input/adapters.h"
#include "giii/usb/esp.h"
#include "giii/usb/host_esp.h"
#include "giii/usb/otg.h"
#include "shell_glue.h"
#include "usb_glue.h"

static const char *TAG = "giii.otg";

#define HOST_BUDGET_MA                                                                             \
    500 /* design value for the port's 5 V switch; not measured (hw.usb.otg_power) */

static struct {
    otg_glue_config_t cfg;
    giii_usb_otg_t otg;
    giii_hid_input_t hid;
    bool hid_open;
    int dev_entry; /* in the device registry (#26) */
    uint8_t modes;
    bool last_vbus;
} *s;

static void vbus_out(bool on)
{
    giii_i2c_dev_t *io = &s->cfg.board->dev[GIII_HW_IOEXP];
    giii_err_t e = giii_aw9523_set(io, 0, GIII_AW9523_P0_USB_OTG_EN, on);
    if (e != GIII_OK) {
        ESP_LOGW(TAG, "USB_OTG_EN %s: %s", on ? "on" : "off", giii_err_name(e));
    }
}

static void hid_close(void)
{
    if (s->hid_open) {
        giii_hid_input_close(&s->hid); /* buttons held go back to neutral */
        s->hid_open = false;
        if (bus_glue_devices() != NULL) {
            giii_devreg_remove(bus_glue_devices(), s->dev_entry);
        }
    }
}

/* --- the state machine's ops ----------------------------------------------------------------- */

static giii_err_t quiesce(void *ctx, uint8_t from, char *why, size_t n)
{
    (void)ctx;
    if (from == GIII_USB_MODE_SYNC && usb_glue_drive_on()) {
        giii_err_t err = usb_glue_drive(false); /* the PC gives the volume back first */
        if (err != GIII_OK) {
            (void)snprintf(why, n, "could not withdraw the USB medium (%s)", giii_err_name(err));
            return err;
        }
        (void)snprintf(why, n, "the USB drive is still connected");
        return GIII_ERR_AGAIN;
    }
    if (from == GIII_USB_MODE_SYNC && usb_glue_msc_busy()) {
        return GIII_ERR_AGAIN; /* checking / importing what the PC left */
    }
    return GIII_OK;
}

static giii_err_t apply(void *ctx, uint8_t mode, char *why, size_t n)
{
    (void)ctx;
    if (s->otg.mode == GIII_USB_MODE_HOST && mode != GIII_USB_MODE_HOST) {
        hid_close();
        giii_usbh_stop();
        vbus_out(false);
        giii_err_t e = giii_usb_esp_device(true);
        if (e != GIII_OK) {
            (void)snprintf(why, n, "the device stack did not come back (%s)", giii_err_name(e));
            return e;
        }
    }
    if (mode == GIII_USB_MODE_HOST) {
        giii_err_t e = giii_usb_esp_device(false);
        if (e == GIII_OK) {
            vbus_out(true);
            e = giii_usbh_start();
        }
        if (e != GIII_OK) {
            vbus_out(false);
            (void)snprintf(why, n, "the USB host did not start (%s)", giii_err_name(e));
        }
        return e;
    }
    vbus_out(false);
    return giii_usb_esp_set_mode(mode);
}

static void revoked(void *ctx, uint32_t owner, uint8_t kind)
{
    (void)ctx;
    ESP_LOGI(TAG, "app %u stops sending %s", (unsigned)owner,
             kind == GIII_USB_LEASE_HID ? "HID input" : "MIDI");
}

static void changed(void *ctx, uint8_t mode, const char *why)
{
    (void)ctx;
    ESP_LOGI(TAG, "USB mode %s%s%s", giii_usb_mode_name(mode), why[0] ? ": " : "", why);
    if (why[0]) {
        shell_glue_notify(GIII_ERR_STATE, why);
    }
}

/* --- lifecycle -------------------------------------------------------------------------------- */

void otg_glue_start(const otg_glue_config_t *cfg)
{
    s = heap_caps_calloc_prefer(1, sizeof(*s), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s == NULL) {
        return;
    }
    s->cfg = *cfg;
    giii_usb_board_t b = {.otg = giii_usb_esp_otg(),
                          .host = giii_usb_esp_otg(),
                          .host_power = cfg->board != NULL &&
                                        cfg->board->dev[GIII_HW_IOEXP].status == GIII_DEV_OK,
                          .host_budget_ma = HOST_BUDGET_MA};
    giii_usb_caps_esp32s3(&b.caps);
    /* the descriptors this build sends: a mode whose descriptor fails the check is not offered */
    s->modes = 1u << GIII_USB_MODE_CHARGE;
    for (uint8_t m = GIII_USB_MODE_SYNC; b.otg && m < GIII_USB_MODE_HOST; m++) {
        size_t len;
        const uint8_t *d = giii_usb_esp_config(m, &len);
        char why[128];
        giii_err_t e = giii_usb_desc_check(d, len, &b.caps, NULL, why, sizeof(why));
        if (e == GIII_OK) {
            s->modes |= (uint8_t)(1u << m);
        } else {
            ESP_LOGE(TAG, "%s descriptor refused: %s", giii_usb_mode_name(m), why);
        }
    }
    if (b.host && b.host_power) {
        s->modes |= 1u << GIII_USB_MODE_HOST;
    }
    if (!b.otg) {
        s->modes = 0; /* nothing to choose: the port is the JTAG console */
    }
    static const giii_usb_otg_ops_t ops = {quiesce, apply, revoked, changed, NULL};
    giii_usb_otg_init(&s->otg, &ops, &b);
    /* the OTG build starts as it always did: CDC + MSC */
    s->otg.mode = s->otg.target = b.otg ? GIII_USB_MODE_SYNC : GIII_USB_MODE_CHARGE;
    ESP_LOGI(TAG, "USB: %s (modes 0x%02x)", giii_usb_mode_name(s->otg.mode), s->modes);
}

static void host_event(const giii_usbh_event_t *ev, int64_t now)
{
    char why[128] = "";
    switch (ev->kind) {
    case GIII_USBH_ATTACH: {
        giii_err_t e = giii_usb_otg_attach(&s->otg, ev->cls, ev->max_ma, why, sizeof(why));
        size_t dl = 0;
        const uint8_t *rd = giii_usbh_report_desc(&dl);
        if (e == GIII_OK && ev->cls == 0x03 && s->cfg.input != NULL) {
            e = giii_hid_input_open(&s->hid, s->cfg.input, GIII_DEV_USB_HID, "USB", ev->vid,
                                    ev->pid, rd, dl, why, sizeof(why));
            s->hid_open = e == GIII_OK;
            if (s->hid_open && bus_glue_devices() != NULL) {
                /* the same device list as the connectors and the built-in controls */
                s->dev_entry = giii_devreg_add(
                    bus_glue_devices(), GIII_DEVSRC_USB, "USB",
                    s->hid.desc.kind == GIII_HID_KEYBOARD ? "input.keyboard" : "input.gamepad", "",
                    GIII_OWNER_OS);
            }
        } else if (e == GIII_OK) {
            e = GIII_ERR_UNSUPPORTED;
            (void)snprintf(why, sizeof(why), "USB MIDI input from devices is not supported yet");
        }
        giii_usbh_accept(e == GIII_OK, e == GIII_ERR_QUOTA);
        if (e != GIII_OK) {
            giii_usb_otg_detach(&s->otg);
            ESP_LOGW(TAG, "USB device %04x:%04x refused: %s", ev->vid, ev->pid, why);
            shell_glue_notify(e, why);
        } else {
            ESP_LOGI(TAG, "USB device %04x:%04x: HID input", ev->vid, ev->pid);
        }
        break;
    }
    case GIII_USBH_REPORT:
        if (s->hid_open) {
            (void)giii_hid_input_report(&s->hid, ev->data, ev->len, now);
        }
        break;
    case GIII_USBH_GONE:
        hid_close();
        giii_usb_otg_detach(&s->otg);
        break;
    default:
        ESP_LOGW(TAG, "USB host: %.*s", (int)ev->len, (const char *)ev->data);
        break;
    }
}

void otg_glue_poll(int64_t now_us)
{
    if (s == NULL) {
        return;
    }
    /* VBUS from outside: in host mode our own 5 V is on the same wire, so the PMIC cannot
     * tell; the check runs before host mode starts (giii_usb_otg_request) */
    bool vbus = s->cfg.power != NULL && s->cfg.power->battery.vbus;
    if (vbus != s->last_vbus && s->otg.mode != GIII_USB_MODE_HOST) {
        s->last_vbus = vbus;
        giii_usb_otg_vbus(&s->otg, vbus, now_us);
    }
    giii_usb_otg_host_seen(&s->otg,
                           s->otg.mode != GIII_USB_MODE_HOST && giii_usb_esp_host_mounted());
    giii_sup_diag_t d;
    giii_sup_diag(s->cfg.sup, &d);
    giii_usb_otg_foreground(&s->otg, d.foreground);
    giii_usb_otg_tick(&s->otg, now_us);
    giii_usbh_event_t ev;
    for (int i = 0; i < 16 && giii_usbh_poll(&ev); i++) {
        host_event(&ev, now_us);
    }
}

int otg_glue_request(uint8_t mode)
{
    if (s == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    char why[160];
    giii_err_t e = giii_usb_otg_request(&s->otg, mode, esp_timer_get_time(), why, sizeof(why));
    if (e != GIII_OK) {
        ESP_LOGW(TAG, "USB %s: %s", giii_usb_mode_name(mode), why);
    }
    return e;
}

uint8_t otg_glue_mode(void)
{
    return s != NULL ? s->otg.mode : GIII_USB_MODE_CHARGE;
}

uint8_t otg_glue_modes(void)
{
    return s != NULL ? s->modes : 0;
}

bool otg_glue_sending(void)
{
    return s != NULL && giii_usb_otg_sending(&s->otg) != GIII_USB_NO_OWNER;
}

bool otg_glue_sleep_ok(char *why, size_t why_len)
{
    return s == NULL || giii_usb_otg_sleep_ok(&s->otg, why, why_len);
}

giii_err_t otg_glue_lease(giii_owner_t o, uint8_t kind, bool on)
{
    if (s == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    if (!on) {
        giii_usb_otg_release(&s->otg, o);
        return GIII_OK;
    }
    giii_app_instance_t *a = giii_sup_app(s->cfg.sup, o);
    giii_sup_diag_t d;
    giii_sup_diag(s->cfg.sup, &d);
    char why[128];
    giii_err_t e = giii_usb_otg_lease(&s->otg, o, kind, a != NULL ? a->perms_granted : 0,
                                      d.foreground == o, why, sizeof(why));
    if (e != GIII_OK) {
        ESP_LOGW(TAG, "app %u USB output: %s", (unsigned)o, why);
    }
    return e;
}

giii_err_t otg_glue_send(giii_owner_t o, uint8_t what, const uint8_t *data, size_t len)
{
    if (s == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    uint8_t kind = what == 3 ? GIII_USB_LEASE_MIDI : GIII_USB_LEASE_HID;
    if (!giii_usb_otg_may_send(&s->otg, o, kind)) {
        return giii_usb_otg_sending(&s->otg) == o ? GIII_ERR_AGAIN /* no PC yet */
                                                  : GIII_ERR_DENIED;
    }
    if (what == 1 && len == 7) { /* gamepad: buttons lo, hi, hat, x, y, z, rz */
        giii_usb_pad_t p = {.buttons = (uint16_t)(data[0] | data[1] << 8),
                            .hat = (int8_t)data[2],
                            .x = (int8_t)data[3],
                            .y = (int8_t)data[4],
                            .z = (int8_t)data[5],
                            .rz = (int8_t)data[6]};
        uint8_t rep[GIII_USB_PAD_REPORT_LEN];
        giii_usb_pad_pack(&p, rep);
        return giii_usb_esp_hid_send(rep, sizeof(rep));
    }
    if (what == 2 && len == 7) { /* keyboard: modifiers, 6 keys */
        uint8_t rep[GIII_USB_KBD_REPORT_LEN];
        giii_usb_kbd_pack(data[0], data + 1, rep);
        return giii_usb_esp_hid_send(rep, sizeof(rep));
    }
    if (what == 3 && len >= 1 && len <= 3) {
        uint8_t pkt[4];
        giii_err_t e = giii_midi_pack(0, data, len, pkt);
        return e != GIII_OK ? e : giii_usb_esp_midi_send(pkt);
    }
    return GIII_ERR_INVALID_ARG;
}
