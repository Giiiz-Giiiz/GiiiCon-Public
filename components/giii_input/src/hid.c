#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/input/adapters.h"

static giii_err_t refuse(char *why, size_t len, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return GIII_ERR_UNSUPPORTED;
}

#define PAGE_DESKTOP 0x01
#define PAGE_SIMULATION 0x02
#define PAGE_KEYBOARD 0x07
#define PAGE_BUTTON 0x09
#define MAX_DEPTH 8
#define MAX_IDS 8

/* W3C "standard gamepad" order: HID button n+1 -> code. Controllers differ; vid:pid profiles fix
 * that. */
static const uint16_t k_hid_buttons[] = {
    GIII_BTN_A,  GIII_BTN_B,    GIII_BTN_X,      GIII_BTN_Y,     GIII_BTN_L,    GIII_BTN_R,
    GIII_BTN_L2, GIII_BTN_R2,   GIII_BTN_SELECT, GIII_BTN_START, GIII_BTN_L3,   GIII_BTN_R3,
    GIII_BTN_UP, GIII_BTN_DOWN, GIII_BTN_LEFT,   GIII_BTN_RIGHT, GIII_BTN_HOME,
};
#define HID_BUTTONS (sizeof(k_hid_buttons) / sizeof(k_hid_buttons[0]))

static uint8_t axis_for(uint16_t page, uint16_t usage)
{
    if (page == PAGE_DESKTOP) {
        switch (usage) {
        case 0x30:
            return GIII_AXIS_LX;
        case 0x31:
            return GIII_AXIS_LY;
        case 0x32:
            return GIII_AXIS_RX;
        case 0x35:
            return GIII_AXIS_RY;
        case 0x33:
            return GIII_AXIS_LT;
        case 0x34:
            return GIII_AXIS_RT;
        default:
            return 0;
        }
    }
    if (page == PAGE_SIMULATION) {
        return usage == 0xC5 ? GIII_AXIS_LT : (usage == 0xC4 ? GIII_AXIS_RT : 0);
    }
    return 0;
}

static int32_t sext(uint32_t v, unsigned bytes)
{
    if (bytes == 1) {
        return (int8_t)v;
    }
    if (bytes == 2) {
        return (int16_t)v;
    }
    return (int32_t)v;
}

typedef struct {
    uint16_t page;
    int32_t lmin, lmax;
    uint32_t lmax_raw;
    uint8_t size, count, id;
} globals_t;

typedef struct {
    uint16_t usages[GIII_HID_MAX_USAGES];
    uint16_t usage_pages[GIII_HID_MAX_USAGES];
    uint8_t n;
    uint16_t min, max, range_page;
    bool has_min, has_max;
} locals_t;

static uint16_t *id_bits(uint8_t *ids, uint16_t *bits, uint8_t *nids, uint8_t id)
{
    for (uint8_t i = 0; i < *nids; i++) {
        if (ids[i] == id) {
            return &bits[i];
        }
    }
    if (*nids >= MAX_IDS) {
        return NULL;
    }
    ids[*nids] = id;
    bits[*nids] = 0;
    return &bits[(*nids)++];
}

static bool interesting(uint16_t page)
{
    return page == PAGE_DESKTOP || page == PAGE_SIMULATION || page == PAGE_KEYBOARD ||
           page == PAGE_BUTTON;
}

giii_err_t giii_hid_parse(const uint8_t *desc, size_t len, giii_hid_desc_t *out, char *why,
                          size_t why_len)
{
    memset(out, 0, sizeof(*out));
    if (desc == NULL || len == 0 || len > 4096) {
        return refuse(why, why_len, "empty or oversized report descriptor");
    }
    globals_t g;
    memset(&g, 0, sizeof(g));
    locals_t l;
    memset(&l, 0, sizeof(l));
    int depth = 0;
    int app_depth = -1;   /* depth of the supported application collection we are in */
    uint8_t app_kind = 0; /* kind of that collection */
    char first_refusal[64] = "";
    uint8_t ids[MAX_IDS];
    uint16_t bits[MAX_IDS];
    uint8_t nids = 0;

    size_t i = 0;
    while (i < len) {
        uint8_t b = desc[i++];
        if (b == 0xFE) {
            return refuse(why, why_len, "long items are not supported");
        }
        unsigned sz = b & 3u;
        if (sz == 3) {
            sz = 4;
        }
        if (i + sz > len) {
            return refuse(why, why_len, "truncated report descriptor");
        }
        uint32_t data = 0;
        for (unsigned k = 0; k < sz; k++) {
            data |= (uint32_t)desc[i + k] << (8 * k);
        }
        i += sz;
        unsigned type = (b >> 2) & 3u;
        unsigned tag = b >> 4;
        if (type == 0) {      /* main */
            if (tag == 0xA) { /* collection */
                if (++depth > MAX_DEPTH) {
                    return refuse(why, why_len, "collections nested too deeply");
                }
                if (data == 0x01 && app_depth < 0) { /* application */
                    uint16_t page = l.n > 0 ? l.usage_pages[0] : g.page;
                    uint16_t usage = l.n > 0 ? l.usages[0] : 0;
                    uint8_t kind = 0;
                    if (page == PAGE_DESKTOP && (usage == 0x04 || usage == 0x05)) {
                        kind = GIII_HID_GAMEPAD;
                    } else if (page == PAGE_DESKTOP && usage == 0x06) {
                        kind = GIII_HID_KEYBOARD;
                    } else if (first_refusal[0] == '\0') {
                        if (page >= 0xFF00) {
                            (void)snprintf(first_refusal, sizeof(first_refusal),
                                           "vendor-defined device (page 0x%04x)", page);
                        } else if (page == PAGE_DESKTOP && usage == 0x02) {
                            (void)snprintf(first_refusal, sizeof(first_refusal),
                                           "mouse is not supported yet");
                        } else {
                            (void)snprintf(first_refusal, sizeof(first_refusal),
                                           "unsupported device (usage 0x%04x:0x%04x)", page, usage);
                        }
                    }
                    if (kind != 0 && (out->kind == 0 || out->kind == kind)) {
                        out->kind = kind;
                        app_kind = kind;
                        app_depth = depth;
                    }
                }
            } else if (tag == 0xC) { /* end collection */
                if (depth == 0) {
                    return refuse(why, why_len, "unbalanced end collection");
                }
                if (depth == app_depth) {
                    app_depth = -1;
                    app_kind = 0;
                }
                depth--;
            } else if (tag == 0x8) { /* input */
                if (g.size == 0 || g.size > 32 || g.count == 0) {
                    return refuse(why, why_len, "invalid report size / count");
                }
                uint16_t *off = id_bits(ids, bits, &nids, g.id);
                if (off == NULL) {
                    return refuse(why, why_len, "too many report ids");
                }
                uint32_t field_bits = (uint32_t)g.size * g.count;
                if (*off + field_bits > GIII_HID_MAX_REPORT * 8u) {
                    return refuse(why, why_len, "input report longer than %d bytes",
                                  GIII_HID_MAX_REPORT);
                }
                uint16_t page = l.n > 0 ? l.usage_pages[0] : (l.has_min ? l.range_page : g.page);
                bool constant = (data & 1u) != 0;
                if (!constant && app_kind != 0 && interesting(page) && (l.n > 0 || l.has_min)) {
                    if (out->nfields >= GIII_HID_MAX_FIELDS) {
                        return refuse(why, why_len, "too many input fields");
                    }
                    giii_hid_field_t *f = &out->fields[out->nfields++];
                    f->report_id = g.id;
                    f->size = g.size;
                    f->count = g.count;
                    f->variable = (data & 2u) != 0;
                    f->bit_offset = *off;
                    f->usage_page = page;
                    f->logical_min = g.lmin;
                    f->logical_max = g.lmax;
                    if (g.lmin >= 0 && g.lmax < g.lmin) {
                        f->logical_max = (int32_t)g.lmax_raw; /* unsigned max, common quirk */
                    }
                    if (f->logical_min > f->logical_max) {
                        return refuse(why, why_len, "logical minimum above maximum");
                    }
                    if (l.has_min) {
                        if (!l.has_max || l.max < l.min) {
                            return refuse(why, why_len, "usage range without a valid maximum");
                        }
                        f->usage_min = l.min;
                        f->usage_max = l.max;
                    } else {
                        f->nusages = l.n;
                        memcpy(f->usages, l.usages, sizeof(l.usages[0]) * l.n);
                    }
                }
                *off = (uint16_t)(*off + field_bits);
            } else if (tag != 0x9 && tag != 0xB) {
                return refuse(why, why_len, "unknown main item 0x%02x", b);
            }
            memset(&l, 0, sizeof(l)); /* locals end with every main item */
        } else if (type == 1) {       /* global */
            switch (tag) {
            case 0x0:
                g.page = (uint16_t)data;
                break;
            case 0x1:
                g.lmin = sext(data, sz);
                break;
            case 0x2:
                g.lmax = sext(data, sz);
                g.lmax_raw = data;
                break;
            case 0x7:
                g.size = (uint8_t)(data > 255 ? 255 : data);
                break;
            case 0x8:
                if (data == 0 || data > 255) {
                    return refuse(why, why_len, "invalid report id");
                }
                g.id = (uint8_t)data;
                out->report_ids = true;
                break;
            case 0x9:
                g.count = (uint8_t)(data > 255 ? 255 : data);
                break;
            case 0xA:
            case 0xB:
                return refuse(why, why_len, "push / pop items are not supported");
            default:
                break; /* physical range, units: not needed */
            }
        } else if (type == 2) { /* local */
            uint16_t page = sz == 4 ? (uint16_t)(data >> 16) : g.page;
            switch (tag) {
            case 0x0:
                if (l.n < GIII_HID_MAX_USAGES) {
                    l.usages[l.n] = (uint16_t)data;
                    l.usage_pages[l.n] = page;
                    l.n++;
                }
                break;
            case 0x1:
                l.min = (uint16_t)data;
                l.range_page = page;
                l.has_min = true;
                break;
            case 0x2:
                l.max = (uint16_t)data;
                l.has_max = true;
                break;
            case 0xA:
                return refuse(why, why_len, "delimiters are not supported");
            default:
                break;
            }
        } else {
            return refuse(why, why_len, "reserved item type");
        }
    }
    if (depth != 0) {
        return refuse(why, why_len, "unterminated collection");
    }
    if (out->kind == 0) {
        return refuse(why, why_len, "%s",
                      first_refusal[0] != '\0' ? first_refusal : "no application collection");
    }
    if (out->nfields == 0) {
        return refuse(why, why_len, "no usable input fields");
    }
    for (uint8_t f = 0; f < out->nfields; f++) {
        const giii_hid_field_t *fd = &out->fields[f];
        for (uint8_t e = 0; e < fd->count && fd->variable; e++) {
            uint16_t u = fd->nusages > 0
                             ? fd->usages[e < fd->nusages ? e : fd->nusages - 1]
                             : (uint16_t)(fd->usage_min + e > fd->usage_max ? fd->usage_max
                                                                            : fd->usage_min + e);
            if (fd->usage_page == PAGE_BUTTON && u >= 1 && u <= HID_BUTTONS) {
                out->buttons |= 1u << k_hid_buttons[u - 1];
            } else if (fd->usage_page == PAGE_DESKTOP && u == 0x39) {
                out->buttons |= (1u << GIII_BTN_UP) | (1u << GIII_BTN_DOWN) |
                                (1u << GIII_BTN_LEFT) | (1u << GIII_BTN_RIGHT);
            } else if (axis_for(fd->usage_page, u) != 0) {
                out->axes |= (uint8_t)(1u << axis_for(fd->usage_page, u));
            }
        }
    }
    out->buttons &= ~(1u << GIII_BTN_HOME); /* still produced, but never as a mappable button */
    return GIII_OK;
}

static uint32_t get_bits(const uint8_t *p, size_t len, uint32_t off, uint8_t size)
{
    uint32_t v = 0;
    for (uint8_t k = 0; k < size; k++) {
        uint32_t bit = off + k;
        if (bit / 8 < len && (p[bit / 8] >> (bit % 8)) & 1u) {
            v |= 1u << k;
        }
    }
    return v;
}

static int16_t scale(int32_t v, int32_t lo, int32_t hi, bool trigger)
{
    if (v < lo) {
        v = lo;
    }
    if (v > hi) {
        v = hi;
    }
    int64_t span = (int64_t)hi - lo;
    if (trigger) {
        return (int16_t)(((int64_t)(v - lo) * 32767) / span);
    }
    return (int16_t)((((int64_t)(v - lo) * 65534) / span) - 32767);
}

giii_err_t giii_hid_decode(const giii_hid_desc_t *d, const uint8_t *report, size_t len,
                           giii_hid_state_t *st)
{
    if (d == NULL || report == NULL || st == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    uint8_t id = 0;
    if (d->report_ids) {
        if (len < 1) {
            return GIII_ERR_INVALID_ARG;
        }
        id = report[0];
        report++;
        len--;
    }
    bool any = false;
    giii_hid_state_t s = *st;
    uint8_t nkeys = 0;
    bool keys_seen = false;
    bool rollover = false;
    for (uint8_t f = 0; f < d->nfields; f++) {
        const giii_hid_field_t *fd = &d->fields[f];
        if (fd->report_id != id) {
            continue;
        }
        if ((fd->bit_offset + (uint32_t)fd->size * fd->count + 7) / 8 > len) {
            return GIII_ERR_CORRUPT; /* short report: ignore it rather than read zeros */
        }
        any = true;
        for (uint8_t e = 0; e < fd->count; e++) {
            uint32_t raw = get_bits(report, len, fd->bit_offset + (uint32_t)e * fd->size, fd->size);
            int32_t v = (int32_t)raw;
            if (fd->logical_min < 0 && fd->size > 0 && fd->size < 32 &&
                (raw & (1u << (fd->size - 1)))) {
                v = (int32_t)(raw | ~((1u << fd->size) - 1)); /* sign-extend */
            }
            uint16_t u;
            if (!fd->variable) {
                u = (uint16_t)v; /* array: the value is the usage */
                if (fd->usage_page == PAGE_KEYBOARD) {
                    if (!keys_seen) {
                        memset(s.keys, 0, sizeof(s.keys));
                        keys_seen = true;
                    }
                    if (u == 1) {
                        rollover = true; /* ErrorRollOver: the key list is not valid */
                    } else if (u >= 4 && nkeys < 6) {
                        s.keys[nkeys++] = (uint8_t)u;
                    }
                }
                continue;
            }
            u = fd->nusages > 0 ? fd->usages[e < fd->nusages ? e : fd->nusages - 1]
                                : (uint16_t)(fd->usage_min + e > fd->usage_max ? fd->usage_max
                                                                               : fd->usage_min + e);
            if (fd->usage_page == PAGE_BUTTON && u >= 1 && u <= 32) {
                uint32_t bit = 1u << (u - 1);
                s.buttons = v != 0 ? (s.buttons | bit) : (s.buttons & ~bit);
            } else if (fd->usage_page == PAGE_KEYBOARD && u >= 0xE0 && u <= 0xE7) {
                uint8_t bit = (uint8_t)(1u << (u - 0xE0));
                s.modifiers = v != 0 ? (uint8_t)(s.modifiers | bit) : (uint8_t)(s.modifiers & ~bit);
            } else if (fd->usage_page == PAGE_DESKTOP && u == 0x39) {
                int32_t n = fd->logical_max - fd->logical_min + 1;
                if (v < fd->logical_min || v > fd->logical_max || n <= 0) {
                    s.hat = -1; /* null state: centred */
                } else {
                    s.hat = (int8_t)(((v - fd->logical_min) * 8) / n);
                }
            } else {
                uint8_t axis = axis_for(fd->usage_page, u);
                if (axis != 0 && fd->logical_max > fd->logical_min) {
                    bool trig = axis == GIII_AXIS_LT || axis == GIII_AXIS_RT;
                    s.axes[axis] = scale(v, fd->logical_min, fd->logical_max, trig);
                }
            }
        }
    }
    if (!any) {
        return GIII_ERR_NOT_FOUND; /* a report id with nothing we use */
    }
    if (rollover) {
        memcpy(s.keys, st->keys, sizeof(s.keys)); /* keep the last valid key state */
    }
    *st = s;
    return GIII_OK;
}

/* --- adapter ------------------------------------------------------------------------ */

static uint8_t hat_dirs(int8_t hat)
{
    static const uint8_t k[8] = {
        1u << GIII_BTN_UP,    (1u << GIII_BTN_UP) | (1u << GIII_BTN_RIGHT),
        1u << GIII_BTN_RIGHT, (1u << GIII_BTN_DOWN) | (1u << GIII_BTN_RIGHT),
        1u << GIII_BTN_DOWN,  (1u << GIII_BTN_DOWN) | (1u << GIII_BTN_LEFT),
        1u << GIII_BTN_LEFT,  (1u << GIII_BTN_UP) | (1u << GIII_BTN_LEFT),
    };
    return hat >= 0 && hat < 8 ? k[hat] : 0;
}

giii_err_t giii_hid_input_open(giii_hid_input_t *h, giii_input_router_t *r, uint8_t cls,
                               const char *name, uint16_t vid, uint16_t pid, const uint8_t *desc,
                               size_t len, char *why, size_t why_len)
{
    memset(h, 0, sizeof(*h));
    if (cls != GIII_DEV_USB_HID && cls != GIII_DEV_BLE_HID) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_err_t err = giii_hid_parse(desc, len, &h->desc, why, why_len);
    if (err != GIII_OK) {
        return err;
    }
    giii_input_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.cls = cls;
    (void)snprintf(caps.name, sizeof(caps.name), "%s", name != NULL ? name : "HID device");
    caps.buttons = h->desc.buttons;
    caps.axes = h->desc.axes;
    caps.keyboard = h->desc.kind == GIII_HID_KEYBOARD;
    caps.vid = vid;
    caps.pid = pid;
    h->prev.hat = -1;
    h->router = r;
    return giii_input_connect(r, &caps, &h->dev);
}

giii_err_t giii_hid_input_report(giii_hid_input_t *h, const uint8_t *report, size_t len,
                                 int64_t t_us)
{
    if (h->dev == 0) {
        return GIII_ERR_STATE;
    }
    giii_hid_state_t s = h->prev;
    giii_err_t err = giii_hid_decode(&h->desc, report, len, &s);
    if (err != GIII_OK) {
        return err;
    }
    giii_input_router_t *r = h->router;
    /* hat and D-pad buttons may both press a direction: merge before diffing */
    uint32_t prev_codes = 0;
    uint32_t next_codes = 0;
    for (unsigned b = 0; b < HID_BUTTONS; b++) {
        if (h->prev.buttons & (1u << b)) {
            prev_codes |= 1u << k_hid_buttons[b];
        }
        if (s.buttons & (1u << b)) {
            next_codes |= 1u << k_hid_buttons[b];
        }
    }
    prev_codes |= hat_dirs(h->prev.hat);
    next_codes |= hat_dirs(s.hat);
    for (unsigned c = GIII_BTN_UP; c <= GIII_BTN_HOME; c++) {
        uint32_t bit = 1u << c;
        if ((prev_codes ^ next_codes) & bit) {
            giii_input_button(r, h->dev, (uint16_t)c, (next_codes & bit) != 0, t_us);
        }
    }
    for (unsigned a = 1; a < GIII_AXIS_COUNT; a++) {
        if (s.axes[a] != h->prev.axes[a]) {
            giii_input_axis(r, h->dev, (uint8_t)a, s.axes[a], t_us);
        }
    }
    for (uint8_t m = 0; m < 8; m++) {
        uint8_t bit = (uint8_t)(1u << m);
        if ((s.modifiers ^ h->prev.modifiers) & bit) {
            giii_input_button(r, h->dev, GIII_KEY(0xE0 + m), (s.modifiers & bit) != 0, t_us);
        }
    }
    for (int k = 0; k < 6; k++) { /* released keys first, then new ones in report order */
        uint8_t u = h->prev.keys[k];
        if (u != 0 && memchr(s.keys, u, sizeof(s.keys)) == NULL) {
            giii_input_button(r, h->dev, GIII_KEY(u), false, t_us);
        }
    }
    for (int k = 0; k < 6; k++) {
        uint8_t u = s.keys[k];
        if (u != 0 && memchr(h->prev.keys, u, sizeof(h->prev.keys)) == NULL) {
            giii_input_button(r, h->dev, GIII_KEY(u), true, t_us);
        }
    }
    h->prev = s;
    return GIII_OK;
}

void giii_hid_input_close(giii_hid_input_t *h)
{
    if (h->dev != 0) {
        giii_input_disconnect(h->router, h->dev);
        h->dev = 0;
    }
}
