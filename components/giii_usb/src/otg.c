/* USB OTG modes, endpoint plans, descriptor checks, HID and MIDI encoding (#21). */
#include "giii/usb/otg.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/core/supervisor.h"

static giii_err_t bad(char *why, size_t n, giii_err_t err, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static giii_err_t bad(char *why, size_t n, giii_err_t err, const char *fmt, ...)
{
    if (why != NULL && n > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, n, fmt, ap);
        va_end(ap);
    }
    return err;
}

static const char *const k_modes[GIII_USB_MODE_COUNT] = {"charge", "sync", "controller", "midi",
                                                         "host"};

const char *giii_usb_mode_name(uint8_t mode)
{
    return mode < GIII_USB_MODE_COUNT ? k_modes[mode] : "?";
}

int giii_usb_mode_find(const char *name)
{
    for (int i = 0; name != NULL && i < GIII_USB_MODE_COUNT; i++) {
        if (strcmp(k_modes[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

/* --- plans ---------------------------------------------------------------------------------------
 */

void giii_usb_caps_esp32s3(giii_usb_caps_t *out)
{
    /* 6 endpoints besides EP0; 5 IN endpoints at once including EP0 IN; full speed */
    *out = (giii_usb_caps_t){.max_eps = 6, .max_in = 4, .max_periodic = 1350, .max_packet = 64};
}

static const giii_usb_func_t k_cdc = {GIII_USB_FN_CDC, 2, 1, 1}; /* notification: 8 B / 16 ms */
static const giii_usb_func_t k_msc = {GIII_USB_FN_MSC, 1, 1, 0};
static const giii_usb_func_t k_hid = {GIII_USB_FN_HID, 1, 0, 16};  /* 16 B every 1 ms */
static const giii_usb_func_t k_midi = {GIII_USB_FN_MIDI, 1, 1, 0}; /* bulk */

void giii_usb_plan_for(uint8_t mode, giii_usb_plan_t *out)
{
    memset(out, 0, sizeof(*out));
    switch (mode) {
    case GIII_USB_MODE_SYNC:
        out->f[out->n++] = k_cdc;
        out->f[out->n++] = k_msc;
        break;
    case GIII_USB_MODE_CONTROLLER:
        out->f[out->n++] = k_cdc;
        out->f[out->n++] = k_hid;
        break;
    case GIII_USB_MODE_MIDI:
        out->f[out->n++] = k_cdc;
        out->f[out->n++] = k_midi;
        break;
    default:
        break; /* CHARGE enumerates nothing; HOST is the other side */
    }
}

static const char *fn_name(uint8_t fn)
{
    static const char *const k[] = {"?", "CDC", "MSC", "HID", "MIDI", "vendor"};
    return fn < sizeof(k) / sizeof(k[0]) ? k[fn] : "?";
}

giii_err_t giii_usb_plan_check(const giii_usb_plan_t *p, const giii_usb_caps_t *caps, char *why,
                               size_t why_len)
{
    unsigned eps = 0, in = 0, periodic = 0;
    char names[64] = "";
    for (uint8_t i = 0; i < p->n && i < GIII_USB_PLAN_MAX; i++) {
        eps += p->f[i].ep_in + p->f[i].ep_out;
        in += p->f[i].ep_in;
        periodic += p->f[i].periodic;
        size_t at = strlen(names);
        (void)snprintf(names + at, sizeof(names) - at, "%s%s", at ? "+" : "", fn_name(p->f[i].fn));
    }
    if (eps > caps->max_eps) {
        return bad(why, why_len, GIII_ERR_QUOTA, "%s needs %u endpoints; the controller has %u",
                   names, eps, (unsigned)caps->max_eps);
    }
    if (in > caps->max_in) {
        return bad(why, why_len, GIII_ERR_QUOTA,
                   "%s needs %u IN endpoints; the controller runs %u at once", names, in,
                   (unsigned)caps->max_in);
    }
    if (periodic > caps->max_periodic) {
        return bad(why, why_len, GIII_ERR_QUOTA,
                   "%s needs %u bytes of periodic traffic per frame; %u fit", names, periodic,
                   (unsigned)caps->max_periodic);
    }
    return GIII_OK;
}

/* --- configuration descriptors
 * -------------------------------------------------------------------- */

static uint8_t fn_of(uint8_t cls, uint8_t sub)
{
    switch (cls) {
    case 0x02: /* CDC communication */
    case 0x0A: /* CDC data */
        return GIII_USB_FN_CDC;
    case 0x08:
        return GIII_USB_FN_MSC;
    case 0x03:
        return GIII_USB_FN_HID;
    case 0x01:
        return sub == 0x03 || sub == 0x01 ? GIII_USB_FN_MIDI : 0; /* MIDI streaming + control */
    case 0xFF:
        return GIII_USB_FN_VENDOR;
    default:
        return 0;
    }
}

static giii_usb_func_t *fn_slot(giii_usb_plan_t *p, uint8_t fn)
{
    for (uint8_t i = 0; i < p->n; i++) {
        if (p->f[i].fn == fn) {
            return &p->f[i];
        }
    }
    if (p->n == GIII_USB_PLAN_MAX) {
        return NULL;
    }
    p->f[p->n] = (giii_usb_func_t){.fn = fn};
    return &p->f[p->n++];
}

typedef struct {
    uint32_t ifaces; /* bit = interface number seen (alternate setting 0) */
    uint32_t addr_in, addr_out;
    int left; /* endpoint descriptors still expected for the current interface */
    uint8_t alt;
    giii_usb_func_t *cur;
} desc_walk_t;

static giii_err_t on_interface(const uint8_t *d, desc_walk_t *w, giii_usb_plan_t *plan, char *why,
                               size_t n)
{
    if (d[0] < 9) {
        return bad(why, n, GIII_ERR_CORRUPT, "interface descriptor of %u bytes", d[0]);
    }
    if (w->left > 0) {
        return bad(why, n, GIII_ERR_CORRUPT, "interface declares %d more endpoint(s)", w->left);
    }
    uint8_t num = d[2];
    w->alt = d[3];
    w->left = d[4];
    if (num >= 32) {
        return bad(why, n, GIII_ERR_CORRUPT, "interface number %u", num);
    }
    if (w->alt == 0) {
        if (w->ifaces & (1u << num)) {
            return bad(why, n, GIII_ERR_CORRUPT, "interface %u appears twice", num);
        }
        w->ifaces |= 1u << num;
    }
    uint8_t fn = fn_of(d[5], d[6]);
    if (fn == 0) {
        return bad(why, n, GIII_ERR_UNSUPPORTED, "interface class 0x%02x is not offered", d[5]);
    }
    w->cur = fn_slot(plan, fn);
    return w->cur != NULL ? GIII_OK : bad(why, n, GIII_ERR_QUOTA, "too many functions");
}

static giii_err_t on_endpoint(const uint8_t *d, desc_walk_t *w, const giii_usb_caps_t *caps,
                              char *why, size_t n)
{
    if (d[0] < 7) {
        return bad(why, n, GIII_ERR_CORRUPT, "endpoint descriptor of %u bytes", d[0]);
    }
    if (w->cur == NULL || w->left <= 0) {
        return bad(why, n, GIII_ERR_CORRUPT, "endpoint 0x%02x outside its interface", d[2]);
    }
    w->left--;
    uint8_t addr = d[2], num = (uint8_t)(addr & 0x0F), type = (uint8_t)(d[3] & 3);
    uint16_t mps = (uint16_t)((d[4] | d[5] << 8) & 0x7FF);
    uint8_t interval = d[6];
    if (num == 0 || (addr & 0x70) != 0 || type == 0) {
        return bad(why, n, GIII_ERR_CORRUPT, "endpoint 0x%02x is not a data endpoint", addr);
    }
    bool in = (addr & 0x80) != 0;
    if (type == 2 && mps != 8 && mps != 16 && mps != 32 && mps != 64) {
        return bad(why, n, GIII_ERR_CORRUPT, "bulk endpoint 0x%02x of %u bytes", addr, mps);
    }
    if ((type == 3 && (mps == 0 || mps > caps->max_packet || interval == 0)) ||
        (type == 1 && (mps > 1023 || interval != 1))) {
        return bad(why, n, GIII_ERR_CORRUPT, "endpoint 0x%02x: %u bytes every %u ms", addr, mps,
                   interval);
    }
    if (w->alt != 0) {
        return GIII_OK; /* alternate settings reuse the addresses of setting 0 */
    }
    uint32_t *used = in ? &w->addr_in : &w->addr_out;
    if (*used & (1u << num)) {
        return bad(why, n, GIII_ERR_CORRUPT, "endpoint 0x%02x appears twice", addr);
    }
    *used |= 1u << num;
    if (in) {
        w->cur->ep_in++;
    } else {
        w->cur->ep_out++;
    }
    if (type == 3) {
        w->cur->periodic = (uint16_t)(w->cur->periodic + (mps + interval - 1) / interval);
    } else if (type == 1) {
        w->cur->periodic = (uint16_t)(w->cur->periodic + mps);
    }
    return GIII_OK;
}

giii_err_t giii_usb_desc_check(const uint8_t *cfg, size_t len, const giii_usb_caps_t *caps,
                               giii_usb_plan_t *out, char *why, size_t why_len)
{
    giii_usb_plan_t plan;
    memset(&plan, 0, sizeof(plan));
    if (cfg == NULL || len < 9 || cfg[0] != 9 || cfg[1] != 0x02) {
        return bad(why, why_len, GIII_ERR_CORRUPT, "not a configuration descriptor");
    }
    size_t total = (size_t)cfg[2] | (size_t)cfg[3] << 8;
    if (total != len) {
        return bad(why, why_len, GIII_ERR_CORRUPT, "wTotalLength %u, %u bytes given",
                   (unsigned)total, (unsigned)len);
    }
    desc_walk_t w = {0};
    giii_err_t err = GIII_OK;
    for (size_t i = 9; i < len && err == GIII_OK;) {
        uint8_t dl = cfg[i];
        if (dl < 2 || i + dl > len) {
            return bad(why, why_len, GIII_ERR_CORRUPT, "descriptor at %u runs past the end",
                       (unsigned)i);
        }
        if (cfg[i + 1] == 0x04) {
            err = on_interface(cfg + i, &w, &plan, why, why_len);
        } else if (cfg[i + 1] == 0x05) {
            err = on_endpoint(cfg + i, &w, caps, why, why_len);
        } else if (cfg[i + 1] == 0x02) {
            err = bad(why, why_len, GIII_ERR_CORRUPT, "a second configuration inside");
        }
        i += dl;
    }
    if (err != GIII_OK) {
        return err;
    }
    if (w.left > 0) {
        return bad(why, why_len, GIII_ERR_CORRUPT, "the last interface lacks %d endpoint(s)",
                   w.left);
    }
    uint32_t want = cfg[4] >= 32 ? 0xFFFFFFFFu : (1u << cfg[4]) - 1u;
    if (cfg[4] == 0 || w.ifaces != want) {
        return bad(why, why_len, GIII_ERR_CORRUPT,
                   "bNumInterfaces %u does not match interfaces 0..n-1", cfg[4]);
    }
    if (out != NULL) {
        *out = plan;
    }
    return giii_usb_plan_check(&plan, caps, why, why_len);
}

/* --- the state machine ---------------------------------------------------------------------------
 */

static void say(giii_usb_otg_t *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(giii_usb_otg_t *o, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(o->why, sizeof(o->why), fmt, ap);
    va_end(ap);
}

static void revoke(giii_usb_otg_t *o)
{
    if (o->lease_owner == GIII_USB_NO_OWNER) {
        return;
    }
    uint32_t who = o->lease_owner;
    uint8_t kind = o->lease_kind;
    o->lease_owner = GIII_USB_NO_OWNER;
    o->lease_kind = 0;
    if (o->ops.revoked != NULL) {
        o->ops.revoked(o->ops.ctx, who, kind);
    }
}

void giii_usb_otg_init(giii_usb_otg_t *o, const giii_usb_otg_ops_t *ops,
                       const giii_usb_board_t *board)
{
    memset(o, 0, sizeof(*o));
    o->ops = *ops;
    o->board = *board;
    o->lease_owner = GIII_USB_NO_OWNER;
}

/* CHARGE is where every failure lands: nothing enumerated, the 5 V switch off. */
static void to_charge(giii_usb_otg_t *o)
{
    char why[96];
    revoke(o);
    if (o->ops.apply != NULL) {
        (void)o->ops.apply(o->ops.ctx, GIII_USB_MODE_CHARGE, why, sizeof(why));
    }
    o->mode = o->target = GIII_USB_MODE_CHARGE;
    o->phase = GIII_USB_PH_IDLE;
    o->host_seen = false;
    o->dev_attached = false;
    o->fails++;
    if (o->ops.changed != NULL) {
        o->ops.changed(o->ops.ctx, o->mode, o->why);
    }
}

giii_err_t giii_usb_otg_request(giii_usb_otg_t *o, uint8_t mode, int64_t now_us, char *why,
                                size_t why_len)
{
    if (mode >= GIII_USB_MODE_COUNT) {
        return bad(why, why_len, GIII_ERR_INVALID_ARG, "no USB mode %u", mode);
    }
    if (o->phase != GIII_USB_PH_IDLE) {
        return bad(why, why_len, GIII_ERR_BUSY, "USB is switching to %s",
                   giii_usb_mode_name(o->target));
    }
    if (mode != GIII_USB_MODE_CHARGE && !o->board.otg) {
        return bad(why, why_len, GIII_ERR_UNSUPPORTED,
                   "this build keeps USB-Serial/JTAG on the port (one PHY): %s needs the OTG "
                   "build",
                   giii_usb_mode_name(mode));
    }
    if (mode == GIII_USB_MODE_HOST) {
        if (!o->board.host || !o->board.host_power) {
            return bad(why, why_len, GIII_ERR_UNSUPPORTED,
                       "this device cannot power a USB device on its port");
        }
        if (o->vbus_in) {
            return bad(why, why_len, GIII_ERR_BUSY,
                       "a PC or a charger powers the port: unplug it, then connect the device "
                       "through an OTG adapter");
        }
    }
    if (mode == o->mode) {
        return GIII_OK;
    }
    giii_usb_plan_t plan;
    giii_usb_plan_for(mode, &plan);
    giii_err_t err = giii_usb_plan_check(&plan, &o->board.caps, why, why_len);
    if (err != GIII_OK) {
        return err;
    }
    revoke(o); /* no app sends anything while the port changes */
    o->target = mode;
    o->phase = GIII_USB_PH_QUIESCE;
    o->since = now_us;
    o->why[0] = '\0';
    giii_usb_otg_tick(o, now_us);
    return GIII_OK;
}

void giii_usb_otg_tick(giii_usb_otg_t *o, int64_t now_us)
{
    char why[96] = "";
    if (o->phase == GIII_USB_PH_QUIESCE) {
        giii_err_t e = o->ops.quiesce != NULL
                           ? o->ops.quiesce(o->ops.ctx, o->mode, why, sizeof(why))
                           : GIII_OK;
        if (e == GIII_ERR_AGAIN) {
            if (now_us - o->since > GIII_USB_QUIESCE_US) {
                say(o, "%s did not stop in time: USB is off", giii_usb_mode_name(o->mode));
                to_charge(o);
            }
            return;
        }
        if (e != GIII_OK) {
            /* something refused to stop (a PC holds the volume): stay as we are */
            say(o, "%s", why[0] ? why : "the current USB use cannot stop now");
            o->target = o->mode;
            o->phase = GIII_USB_PH_IDLE;
            if (o->ops.changed != NULL) {
                o->ops.changed(o->ops.ctx, o->mode, o->why);
            }
            return;
        }
        o->phase = GIII_USB_PH_APPLY;
    }
    if (o->phase == GIII_USB_PH_APPLY) {
        giii_err_t e =
            o->ops.apply != NULL ? o->ops.apply(o->ops.ctx, o->target, why, sizeof(why)) : GIII_OK;
        if (e != GIII_OK) {
            say(o, "%s: %s", giii_usb_mode_name(o->target), why[0] ? why : giii_err_name(e));
            to_charge(o);
            return;
        }
        o->mode = o->target;
        o->phase = GIII_USB_PH_IDLE;
        o->host_seen = false;
        o->dev_attached = false;
        if (o->ops.changed != NULL) {
            o->ops.changed(o->ops.ctx, o->mode, "");
        }
    }
}

void giii_usb_otg_vbus(giii_usb_otg_t *o, bool present, int64_t now_us)
{
    (void)now_us;
    o->vbus_in = present;
    if (present && o->mode == GIII_USB_MODE_HOST) {
        /* two sources on one wire: our 5 V goes off at once, no quiescing first */
        say(o, "a PC or charger was connected where a USB device was expected: 5 V output off");
        to_charge(o);
        return;
    }
    if (!present) {
        o->host_seen = false;
        revoke(o); /* the cable was pulled mid-use */
    }
}

void giii_usb_otg_host_seen(giii_usb_otg_t *o, bool seen)
{
    o->host_seen = seen;
    if (!seen) {
        revoke(o);
    }
}

giii_err_t giii_usb_otg_attach(giii_usb_otg_t *o, uint8_t usb_class, uint16_t max_ma, char *why,
                               size_t why_len)
{
    if (o->mode != GIII_USB_MODE_HOST) {
        return bad(why, why_len, GIII_ERR_STATE, "USB is not in host mode");
    }
    if (max_ma > o->board.host_budget_ma) {
        return bad(why, why_len, GIII_ERR_QUOTA,
                   "the device asks for %u mA; this port gives %u mA: use a powered hub",
                   (unsigned)max_ma, (unsigned)o->board.host_budget_ma);
    }
    static const struct {
        uint8_t cls;
        const char *name;
    } known[] = {{0x01, "audio"},   {0x02, "communication"}, {0x06, "camera (still image)"},
                 {0x07, "printer"}, {0x08, "mass storage"},  {0x09, "hub"},
                 {0x0E, "video"},   {0xE0, "wireless"},      {0xFF, "vendor-specific"}};
    if (usb_class != 0x03 && usb_class != 0x01) {
        const char *name = "unknown";
        for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
            name = known[i].cls == usb_class ? known[i].name : name;
        }
        return bad(why, why_len, GIII_ERR_UNSUPPORTED,
                   "USB class 0x%02x (%s) has no driver on this OS", usb_class, name);
    }
    o->dev_attached = true;
    o->dev_class = usb_class;
    o->dev_ma = max_ma;
    return GIII_OK;
}

void giii_usb_otg_detach(giii_usb_otg_t *o)
{
    o->dev_attached = false;
    o->dev_class = 0;
    o->dev_ma = 0;
}

void giii_usb_otg_set_busy(giii_usb_otg_t *o, bool busy)
{
    o->busy = busy;
}

bool giii_usb_otg_sleep_ok(const giii_usb_otg_t *o, char *why, size_t why_len)
{
    if (o->phase != GIII_USB_PH_IDLE) {
        (void)bad(why, why_len, GIII_ERR_BUSY, "USB is switching modes");
        return false;
    }
    if (o->busy) {
        (void)bad(why, why_len, GIII_ERR_BUSY, "a USB transfer is running");
        return false;
    }
    if (o->mode == GIII_USB_MODE_HOST && o->dev_attached) {
        (void)bad(why, why_len, GIII_ERR_BUSY, "a USB device is connected");
        return false;
    }
    return true;
}

giii_err_t giii_usb_otg_lease(giii_usb_otg_t *o, uint32_t owner, uint8_t kind, uint32_t perms,
                              bool foreground, char *why, size_t why_len)
{
    uint8_t need = kind == GIII_USB_LEASE_HID    ? GIII_USB_MODE_CONTROLLER
                   : kind == GIII_USB_LEASE_MIDI ? GIII_USB_MODE_MIDI
                                                 : GIII_USB_MODE_COUNT;
    if (need == GIII_USB_MODE_COUNT) {
        return bad(why, why_len, GIII_ERR_INVALID_ARG, "no USB output %u", kind);
    }
    if (!(perms & GIII_PERM_HID_OUTPUT)) {
        return bad(why, why_len, GIII_ERR_DENIED, "sending input to a PC needs hid_output");
    }
    if (!foreground) {
        return bad(why, why_len, GIII_ERR_DENIED, "only the app on screen sends input");
    }
    if (o->mode != need || o->phase != GIII_USB_PH_IDLE) {
        return bad(why, why_len, GIII_ERR_STATE,
                   "USB is not in %s mode: the owner turns it on in Settings > USB",
                   giii_usb_mode_name(need));
    }
    if (o->lease_owner != GIII_USB_NO_OWNER && o->lease_owner != owner) {
        return bad(why, why_len, GIII_ERR_BUSY, "another app sends input");
    }
    o->lease_owner = owner;
    o->lease_kind = kind;
    return GIII_OK;
}

void giii_usb_otg_release(giii_usb_otg_t *o, uint32_t owner)
{
    if (o->lease_owner == owner) {
        revoke(o);
    }
}

void giii_usb_otg_foreground(giii_usb_otg_t *o, uint32_t owner)
{
    if (o->lease_owner != GIII_USB_NO_OWNER && o->lease_owner != owner) {
        revoke(o);
    }
}

bool giii_usb_otg_may_send(const giii_usb_otg_t *o, uint32_t owner, uint8_t kind)
{
    return o->lease_owner == owner && o->lease_kind == kind && o->host_seen &&
           o->phase == GIII_USB_PH_IDLE;
}

uint32_t giii_usb_otg_sending(const giii_usb_otg_t *o)
{
    return o->lease_owner;
}

/* --- HID -------------------------------------------------------------------------------------- */

static const uint8_t k_hid_desc[] = {
    /* gamepad: 16 buttons, a hat, X Y Z Rz */
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x85, GIII_USB_PAD_REPORT_ID, /* */
    0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x10, 0x81,
    0x02, /* buttons */
    0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00, 0x46, 0x3B, 0x01, 0x65, 0x14, 0x75,
    0x08, 0x95, 0x01, 0x81, 0x42, 0x65, 0x00, /* hat, null when centred */
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x04,
    0x81, 0x02, /* axes */
    0xC0,
    /* keyboard: modifiers, reserved, 6 keys */
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, GIII_USB_KBD_REPORT_ID, /* */
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81,
    0x02,                               /* modifiers */
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01, /* reserved */
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81,
    0x00, /* keys */
    0xC0};

_Static_assert(sizeof(k_hid_desc) == GIII_USB_HID_DESC_LEN, "update GIII_USB_HID_DESC_LEN");

const uint8_t *giii_usb_hid_descriptor(size_t *len)
{
    *len = sizeof(k_hid_desc);
    return k_hid_desc;
}

static uint8_t axis8(int8_t v)
{
    return (uint8_t)(v == -128 ? -127 : v); /* the descriptor's range is -127..127 */
}

void giii_usb_pad_pack(const giii_usb_pad_t *p, uint8_t out[GIII_USB_PAD_REPORT_LEN])
{
    out[0] = GIII_USB_PAD_REPORT_ID;
    out[1] = (uint8_t)(p->buttons & 0xFF);
    out[2] = (uint8_t)(p->buttons >> 8);
    out[3] = p->hat >= 0 && p->hat <= 7 ? (uint8_t)p->hat : 8; /* 8: outside 0..7 = centred */
    out[4] = axis8(p->x);
    out[5] = axis8(p->y);
    out[6] = axis8(p->z);
    out[7] = axis8(p->rz);
}

void giii_usb_kbd_pack(uint8_t modifiers, const uint8_t keys[6],
                       uint8_t out[GIII_USB_KBD_REPORT_LEN])
{
    out[0] = GIII_USB_KBD_REPORT_ID;
    out[1] = modifiers;
    out[2] = 0;
    for (int i = 0; i < 6; i++) {
        out[3 + i] = keys != NULL && keys[i] <= 0x65 ? keys[i] : 0;
    }
}

/* --- MIDI ------------------------------------------------------------------------------------- */

giii_err_t giii_midi_pack(uint8_t cable, const uint8_t *msg, size_t len, uint8_t out[4])
{
    if (cable > 15 || msg == NULL || len == 0 || len > 3 || msg[0] < 0x80) {
        return GIII_ERR_INVALID_ARG;
    }
    for (size_t i = 1; i < len; i++) {
        if (msg[i] >= 0x80) {
            return GIII_ERR_INVALID_ARG;
        }
    }
    uint8_t st = msg[0], cin, want;
    if (st < 0xF0) {
        cin = (uint8_t)(st >> 4);
        want = cin == 0xC || cin == 0xD ? 2 : 3;
    } else if (st == 0xF1 || st == 0xF3) {
        cin = 0x2;
        want = 2;
    } else if (st == 0xF2) {
        cin = 0x3;
        want = 3;
    } else if (st == 0xF6 || st >= 0xF8) {
        cin = st == 0xF6 ? 0x5 : 0xF;
        want = 1;
    } else {
        return GIII_ERR_UNSUPPORTED; /* SysEx (F0 .. F7) and undefined F4 / F5 / F9 / FD */
    }
    if (st == 0xF9 || st == 0xFD || len != want) {
        return st == 0xF9 || st == 0xFD ? GIII_ERR_UNSUPPORTED : GIII_ERR_INVALID_ARG;
    }
    out[0] = (uint8_t)(cable << 4 | cin);
    out[1] = st;
    out[2] = len > 1 ? msg[1] : 0;
    out[3] = len > 2 ? msg[2] : 0;
    return GIII_OK;
}

bool giii_midi_unpack(const uint8_t pkt[4], giii_midi_msg_t *out)
{
    uint8_t cin = pkt[0] & 0x0F, st = pkt[1];
    uint8_t len;
    switch (cin) {
    case 0x8:
    case 0x9:
    case 0xA:
    case 0xB:
    case 0xE:
        len = 3;
        if ((st >> 4) != cin) {
            return false;
        }
        break;
    case 0xC:
    case 0xD:
        len = 2;
        if ((st >> 4) != cin) {
            return false;
        }
        break;
    case 0x2:
        len = 2;
        if (st != 0xF1 && st != 0xF3) {
            return false;
        }
        break;
    case 0x3:
        len = 3;
        if (st != 0xF2) {
            return false;
        }
        break;
    case 0x5:
        len = 1;
        if (st != 0xF6) {
            return false; /* or the end of a SysEx */
        }
        break;
    case 0xF:
        len = 1;
        if (st < 0xF8 || st == 0xF9 || st == 0xFD) {
            return false; /* F9 and FD are undefined */
        }
        break;
    default:
        return false; /* reserved, cable events and SysEx */
    }
    for (uint8_t i = 1; i < len; i++) {
        if (pkt[1 + i] >= 0x80) {
            return false;
        }
    }
    *out = (giii_midi_msg_t){.status = st,
                             .data = {len > 1 ? pkt[2] : 0, len > 2 ? pkt[3] : 0},
                             .len = len,
                             .cable = (uint8_t)(pkt[0] >> 4)};
    return true;
}
