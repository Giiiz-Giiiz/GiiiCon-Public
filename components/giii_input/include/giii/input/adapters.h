/*
 * Input adapters (#13): external D-pad / buttons on GPIO or an IO expander,
 * and HID (USB host or BLE; the transport lives in #17/#20, the report format
 * is the same). Both only translate into router calls, so remapping, HOME and
 * neutral-on-disconnect behave the same as for every other source.
 */
#pragma once

#include "giii/input/input.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- GPIO / IO expander buttons ---------------------------------------------- */

#define GIII_GPIO_INPUT_MAX 16

typedef struct {
    uint8_t bit;   /* bit in the sampled mask */
    uint16_t code; /* button; GIII_BTN_HOME gives a physical HOME key */
} giii_gpio_map_t;

typedef struct {
    giii_input_router_t *router;
    uint8_t dev;
    uint8_t n;
    giii_gpio_map_t map[GIII_GPIO_INPUT_MAX];
    int64_t debounce_us;
    uint32_t stable;    /* debounced state, bit set = pressed */
    uint32_t candidate; /* bits currently differing from `stable` */
    int64_t since_us[32];
    /* Optional: holding one mapped button turns it into HOME (giii_gpio_input_hold_home). */
    uint16_t hold_code; /* 0 = off */
    int64_t hold_us;
    int64_t hold_down_us; /* when that button became pressed */
    bool hold_fired;      /* HOME is down for this press */
} giii_gpio_input_t;

giii_err_t giii_gpio_input_init(giii_gpio_input_t *g, giii_input_router_t *r, const char *name,
                                const giii_gpio_map_t *map, uint8_t n, uint16_t debounce_ms);
/* pressed: bit set = pressed (invert active-low pins before calling). */
void giii_gpio_input_sample(giii_gpio_input_t *g, uint32_t pressed, int64_t t_us);
void giii_gpio_input_close(giii_gpio_input_t *g);
/*
 * For a board without a free key for HOME (e.g. the Pocket pad): holding the mapped button
 * `code` for `hold_ms` (100..5000) presses HOME, timed from when `code` was pressed. The
 * router then releases `code` for the app (neutral), HOME fires when the button is let go,
 * and the emergency menu opens if it is still held after the router's emergency hold
 * (2 s from the first press). A shorter press is `code` as usual. code 0 turns it off.
 * Turning it off or closing the adapter while HOME is down lets HOME go, which fires HOME
 * (the router has no way to take a press back).
 */
giii_err_t giii_gpio_input_hold_home(giii_gpio_input_t *g, uint16_t code, uint16_t hold_ms);

/* --- HID ------------------------------------------------------------------------- */

#define GIII_HID_MAX_FIELDS 24
#define GIII_HID_MAX_REPORT 64 /* bytes, without the report id */
#define GIII_HID_MAX_USAGES 16

typedef enum {
    GIII_HID_GAMEPAD = 1, /* joystick or gamepad */
    GIII_HID_KEYBOARD = 2,
} giii_hid_kind_t;

typedef struct {
    uint8_t report_id;
    uint8_t size;  /* bits per element, 1..32 */
    uint8_t count; /* elements */
    bool variable; /* else array (keyboard key slots) */
    uint16_t bit_offset;
    uint16_t usage_page;
    uint16_t usage_min, usage_max; /* range; or the explicit list below */
    uint8_t nusages;
    uint16_t usages[GIII_HID_MAX_USAGES];
    int32_t logical_min, logical_max;
} giii_hid_field_t;

typedef struct {
    uint8_t kind; /* giii_hid_kind_t */
    bool report_ids;
    uint8_t nfields;
    giii_hid_field_t fields[GIII_HID_MAX_FIELDS];
    uint32_t buttons; /* gamepad buttons this device can produce (bit = giii_button_t) */
    uint8_t axes;     /* bit = giii_axis_t */
} giii_hid_desc_t;

/*
 * Parses a report descriptor. Unsupported devices are refused with a reason
 * the UI can show ("vendor-defined device", "mouse is not supported", ...).
 * Collections of other kinds next to a supported one (e.g. consumer keys on a
 * keyboard) are ignored.
 */
giii_err_t giii_hid_parse(const uint8_t *desc, size_t len, giii_hid_desc_t *out, char *why,
                          size_t why_len);

typedef struct {
    uint32_t buttons; /* bit n = HID button n+1 */
    int16_t axes[GIII_AXIS_COUNT];
    int8_t hat; /* -1 centred, 0..7 = N, NE, E, ... */
    uint8_t modifiers;
    uint8_t keys[6];
} giii_hid_state_t;

/* Decodes one input report (including the report id byte when ids are used). */
giii_err_t giii_hid_decode(const giii_hid_desc_t *d, const uint8_t *report, size_t len,
                           giii_hid_state_t *st);

typedef struct {
    giii_input_router_t *router;
    uint8_t dev;
    giii_hid_desc_t desc;
    giii_hid_state_t prev;
} giii_hid_input_t;

/* Parses, then connects as a router device. Nothing is connected on refusal. */
giii_err_t giii_hid_input_open(giii_hid_input_t *h, giii_input_router_t *r, uint8_t cls,
                               const char *name, uint16_t vid, uint16_t pid, const uint8_t *desc,
                               size_t len, char *why, size_t why_len);
giii_err_t giii_hid_input_report(giii_hid_input_t *h, const uint8_t *report, size_t len,
                                 int64_t t_us);
void giii_hid_input_close(giii_hid_input_t *h);

#ifdef __cplusplus
}
#endif
