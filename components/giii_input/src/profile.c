#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/input/input.h"
#include "giii/json.h"

static giii_err_t bad(char *why, size_t len, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return GIII_ERR_INVALID_ARG;
}

static const char *const k_buttons[] = {
    NULL, "up", "down", "left", "right", "a",      "b",  "x",  "y",
    "l",  "r",  "l2",   "r2",   "start", "select", "l3", "r3",
};

static const struct {
    const char *name;
    uint8_t usage;
} k_keys[] = {
    {"enter", 0x28}, {"escape", 0x29}, {"backspace", 0x2A}, {"tab", 0x2B}, {"space", 0x2C},
    {"right", 0x4F}, {"left", 0x50},   {"down", 0x51},      {"up", 0x52},
};

static const char *const k_classes[] = {"any",     "touch",   "softpad", "gpio",
                                        "usb_hid", "ble_hid", "keyboard"};

int giii_input_class_from_name(const char *name)
{
    for (size_t i = 0; i < sizeof(k_classes) / sizeof(k_classes[0]); i++) {
        if (strcmp(name, k_classes[i]) == 0) {
            return (int)i;
        }
    }
    return -1;
}

uint16_t giii_input_code_from_name(const char *name)
{
    if (name == NULL) {
        return 0;
    }
    if (strcmp(name, "home") == 0) {
        return GIII_BTN_HOME;
    }
    for (size_t i = 1; i < sizeof(k_buttons) / sizeof(k_buttons[0]); i++) {
        if (strcmp(name, k_buttons[i]) == 0) {
            return (uint16_t)i;
        }
    }
    if (strncmp(name, "key:", 4) != 0) {
        return 0;
    }
    const char *k = name + 4;
    if (k[0] >= 'a' && k[0] <= 'z' && k[1] == '\0') {
        return GIII_KEY(0x04 + (k[0] - 'a'));
    }
    if (k[0] >= '1' && k[0] <= '9' && k[1] == '\0') {
        return GIII_KEY(0x1E + (k[0] - '1'));
    }
    if (k[0] == '0' && k[1] == '\0') {
        return GIII_KEY(0x27);
    }
    for (size_t i = 0; i < sizeof(k_keys) / sizeof(k_keys[0]); i++) {
        if (strcmp(k, k_keys[i].name) == 0) {
            return GIII_KEY(k_keys[i].usage);
        }
    }
    if (k[0] == '0' && k[1] == 'x' && k[2] != '\0' && strlen(k) <= 4) {
        char *end = NULL;
        unsigned long u = strtoul(k + 2, &end, 16);
        if (end != NULL && *end == '\0' && giii_input_code_valid(GIII_KEY(u))) {
            return GIII_KEY(u);
        }
    }
    return 0;
}

const char *giii_input_code_name(uint16_t code, char *out, size_t cap)
{
    if (code == GIII_BTN_HOME) {
        (void)snprintf(out, cap, "home");
    } else if (code >= GIII_BTN_UP && code <= GIII_BTN_R3) {
        (void)snprintf(out, cap, "%s", k_buttons[code]);
    } else if (code >= GIII_KEY(0x04) && code <= GIII_KEY(0x1D)) {
        (void)snprintf(out, cap, "key:%c", 'a' + (code - GIII_KEY(0x04)));
    } else if (code >= GIII_KEY(0x1E) && code <= GIII_KEY(0x26)) {
        (void)snprintf(out, cap, "key:%c", '1' + (code - GIII_KEY(0x1E)));
    } else if (code == GIII_KEY(0x27)) {
        (void)snprintf(out, cap, "key:0");
    } else {
        (void)snprintf(out, cap, "key:0x%02x", (unsigned)(code - GIII_KEY_BASE));
        for (size_t i = 0; i < sizeof(k_keys) / sizeof(k_keys[0]); i++) {
            if (GIII_KEY(k_keys[i].usage) == code) {
                (void)snprintf(out, cap, "key:%s", k_keys[i].name);
            }
        }
    }
    return out;
}

void giii_input_profile_init(giii_input_profile_t *p, const char *name)
{
    memset(p, 0, sizeof(*p));
    (void)snprintf(p->name, sizeof(p->name), "%s", name != NULL ? name : "profile");
    p->repeat_delay_ms = 400;
    p->repeat_interval_ms = 80;
    p->long_press_ms = 600;
    p->debounce_ms = 20;
}

static bool valid_action_name(const char *n)
{
    if (n[0] == '\0') {
        return false;
    }
    for (const char *c = n; *c; c++) {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '.' ||
              *c == '-')) {
            return false;
        }
    }
    return true;
}

uint8_t giii_input_profile_find_action(const giii_input_profile_t *p, const char *name)
{
    for (uint8_t i = 0; i < p->nactions && i < GIII_INPUT_MAX_ACTIONS; i++) {
        if (strncmp(p->actions[i], name, GIII_INPUT_ACTION_NAME) == 0) {
            return (uint8_t)(i + 1);
        }
    }
    return 0;
}

uint8_t giii_input_profile_action(giii_input_profile_t *p, const char *name)
{
    if (name == NULL || strlen(name) >= GIII_INPUT_ACTION_NAME || !valid_action_name(name)) {
        return 0;
    }
    uint8_t id = giii_input_profile_find_action(p, name);
    if (id != 0 || p->nactions >= GIII_INPUT_MAX_ACTIONS) {
        return id;
    }
    (void)snprintf(p->actions[p->nactions], GIII_INPUT_ACTION_NAME, "%s", name);
    return ++p->nactions;
}

giii_err_t giii_input_profile_bind(giii_input_profile_t *p, uint8_t device_class, uint16_t code,
                                   const char *action, uint8_t flags)
{
    if (p->nbind >= GIII_INPUT_MAX_BINDINGS) {
        return GIII_ERR_NO_SPACE;
    }
    uint8_t a = giii_input_profile_action(p, action);
    if (a == 0) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_binding_t *b = &p->bind[p->nbind++];
    memset(b, 0, sizeof(*b));
    b->device_class = device_class;
    b->code = code;
    b->action = a;
    b->flags = flags;
    return GIII_OK;
}

static bool action_ok(const giii_input_profile_t *p, uint8_t a)
{
    return a <= p->nactions;
}

giii_err_t giii_input_profile_validate(const giii_input_profile_t *p, char *why, size_t why_len)
{
    if (p == NULL) {
        return bad(why, why_len, "no profile");
    }
    if (p->name[0] == '\0' || memchr(p->name, '\0', sizeof(p->name)) == NULL) {
        return bad(why, why_len, "profile needs a name");
    }
    if (memchr(p->app, '\0', sizeof(p->app)) == NULL) {
        return bad(why, why_len, "app id too long");
    }
    if (p->device_class >= GIII_DEV_CLASS_COUNT || p->device_class == GIII_DEV_POWER_KEY) {
        return bad(why, why_len, "device class %u cannot have a profile", p->device_class);
    }
    if (p->nactions > GIII_INPUT_MAX_ACTIONS) {
        return bad(why, why_len, "too many actions (max %d)", GIII_INPUT_MAX_ACTIONS);
    }
    for (uint8_t i = 0; i < p->nactions; i++) {
        if (memchr(p->actions[i], '\0', GIII_INPUT_ACTION_NAME) == NULL ||
            !valid_action_name(p->actions[i])) {
            return bad(why, why_len, "action %u has an invalid name", (unsigned)i + 1);
        }
        for (uint8_t k = 0; k < i; k++) {
            if (strcmp(p->actions[k], p->actions[i]) == 0) {
                return bad(why, why_len, "action \"%s\" is declared twice", p->actions[i]);
            }
        }
    }
    if (p->nbind > GIII_INPUT_MAX_BINDINGS) {
        return bad(why, why_len, "too many bindings (max %d)", GIII_INPUT_MAX_BINDINGS);
    }
    for (uint8_t i = 0; i < p->nbind; i++) {
        const giii_binding_t *b = &p->bind[i];
        if (b->code == GIII_BTN_HOME) {
            return bad(why, why_len,
                       "binding %u: HOME is reserved for the system and cannot be "
                       "mapped",
                       (unsigned)i + 1);
        }
        if (!giii_input_code_valid(b->code)) {
            return bad(why, why_len, "binding %u: unknown input code %u", (unsigned)i + 1, b->code);
        }
        if (b->device_class >= GIII_DEV_CLASS_COUNT || b->device_class == GIII_DEV_POWER_KEY) {
            return bad(why, why_len, "binding %u: invalid device class", (unsigned)i + 1);
        }
        if (b->action == 0 || !action_ok(p, b->action) || !action_ok(p, b->long_action)) {
            return bad(why, why_len, "binding %u: action out of range", (unsigned)i + 1);
        }
        if (b->flags & (uint8_t)~GIII_INPUT_BIND_REPEAT) {
            return bad(why, why_len, "binding %u: unknown flags", (unsigned)i + 1);
        }
    }
    if (p->naxes > GIII_INPUT_MAX_AXIS_BINDINGS) {
        return bad(why, why_len, "too many axis bindings (max %d)", GIII_INPUT_MAX_AXIS_BINDINGS);
    }
    for (uint8_t i = 0; i < p->naxes; i++) {
        const giii_axis_binding_t *a = &p->axes[i];
        if (a->axis == 0 || a->axis >= GIII_AXIS_COUNT) {
            return bad(why, why_len, "axis binding %u: unknown axis", (unsigned)i + 1);
        }
        if (a->device_class >= GIII_DEV_CLASS_COUNT || a->device_class == GIII_DEV_POWER_KEY) {
            return bad(why, why_len, "axis binding %u: invalid device class", (unsigned)i + 1);
        }
        if (!action_ok(p, a->action_neg) || !action_ok(p, a->action_pos) ||
            !action_ok(p, a->action_analog)) {
            return bad(why, why_len, "axis binding %u: action out of range", (unsigned)i + 1);
        }
        if (a->action_neg == 0 && a->action_pos == 0 && a->action_analog == 0) {
            return bad(why, why_len, "axis binding %u: maps to nothing", (unsigned)i + 1);
        }
        if (a->dead_zone > 32000) {
            return bad(why, why_len, "axis binding %u: dead zone above 32000", (unsigned)i + 1);
        }
        if (a->threshold > 32767) {
            return bad(why, why_len, "axis binding %u: threshold above 32767", (unsigned)i + 1);
        }
    }
    if (p->repeat_delay_ms != 0 && (p->repeat_delay_ms < 50 || p->repeat_delay_ms > 2000 ||
                                    p->repeat_interval_ms < 16 || p->repeat_interval_ms > 1000)) {
        return bad(why, why_len, "repeat must be delay 50..2000 ms and interval 16..1000 ms");
    }
    if (p->long_press_ms < 200 || p->long_press_ms > 5000) {
        return bad(why, why_len, "long_press_ms must be 200..5000");
    }
    if (p->debounce_ms > 100) {
        return bad(why, why_len, "debounce_ms must be 0..100");
    }
    if (p->rotation > 3) {
        return bad(why, why_len, "rotation must be 0..3");
    }
    return GIII_OK;
}

/* --- JSON import ------------------------------------------------------------- */

#define PROFILE_TOKS 512

static bool key_allowed(const giii_json_t *j, int key, const char *const *allowed)
{
    for (; *allowed != NULL; allowed++) {
        if (giii_json_eq(j, key, *allowed)) {
            return true;
        }
    }
    return false;
}

/* Strict: unknown keys are errors, so a typo cannot silently drop a setting. */
static giii_err_t only_keys(const giii_json_t *j, int obj, const char *const *allowed,
                            const char *where, char *why, size_t len)
{
    if (obj < 0 || j->toks[obj].type != GIII_JSON_OBJECT) {
        return bad(why, len, "%s must be an object", where);
    }
    int k = obj + 1;
    for (uint32_t i = 0; i < j->toks[obj].count; i++) {
        if (!key_allowed(j, k, allowed)) {
            char name[24];
            if (giii_json_str(j, k, name, sizeof(name)) != GIII_OK) {
                (void)snprintf(name, sizeof(name), "?");
            }
            return bad(why, len, "%s: unknown key \"%s\"", where, name);
        }
        k = (int)j->toks[k + 1].next;
    }
    return GIII_OK;
}

static giii_err_t opt_u32(const giii_json_t *j, int obj, const char *key, uint32_t max,
                          uint32_t *out, const char *where, char *why, size_t len)
{
    int t = giii_json_find(j, obj, key);
    if (t < 0) {
        return GIII_OK;
    }
    if (giii_json_u32(j, t, out) != GIII_OK || *out > max) {
        return bad(why, len, "%s.%s must be an integer 0..%u", where, key, (unsigned)max);
    }
    return GIII_OK;
}

static giii_err_t opt_bool(const giii_json_t *j, int obj, const char *key, bool *out,
                           const char *where, char *why, size_t len)
{
    int t = giii_json_find(j, obj, key);
    if (t >= 0 && giii_json_bool(j, t, out) != GIII_OK) {
        return bad(why, len, "%s.%s must be true or false", where, key);
    }
    return GIII_OK;
}

static giii_err_t opt_class(const giii_json_t *j, int obj, uint8_t *out, const char *where,
                            char *why, size_t len)
{
    int t = giii_json_find(j, obj, "device");
    if (t < 0) {
        return GIII_OK;
    }
    char name[16];
    int c =
        giii_json_str(j, t, name, sizeof(name)) == GIII_OK ? giii_input_class_from_name(name) : -1;
    if (c < 0) {
        return bad(why, len, "%s.device is not a known device class", where);
    }
    *out = (uint8_t)c;
    return GIII_OK;
}

static giii_err_t opt_action(const giii_json_t *j, int obj, const char *key,
                             const giii_input_profile_t *p, uint8_t *out, const char *where,
                             char *why, size_t len)
{
    int t = giii_json_find(j, obj, key);
    if (t < 0) {
        return GIII_OK;
    }
    char name[GIII_INPUT_ACTION_NAME];
    if (giii_json_str(j, t, name, sizeof(name)) != GIII_OK) {
        return bad(why, len, "%s.%s must be an action name", where, key);
    }
    *out = giii_input_profile_find_action(p, name);
    if (*out == 0) {
        return bad(why, len, "%s.%s: action \"%s\" is not declared in actions", where, key, name);
    }
    return GIII_OK;
}

#define TRY(expr)                                                                                  \
    do {                                                                                           \
        giii_err_t e_ = (expr);                                                                    \
        if (e_ != GIII_OK) {                                                                       \
            return e_;                                                                             \
        }                                                                                          \
    } while (0)

static const char *const k_top[] = {"schema",   "name",        "app",           "device",
                                    "vid",      "pid",         "actions",       "bindings",
                                    "axes",     "repeat",      "long_press_ms", "debounce_ms",
                                    "rotation", "left_handed", "follow_finger", NULL};
static const char *const k_bind[] = {"input", "action", "long_action", "repeat", "device", NULL};
static const char *const k_axis[] = {"axis",      "negative", "positive", "analog", "dead_zone",
                                     "threshold", "invert",   "device",   NULL};
static const char *const k_repeat[] = {"delay_ms", "interval_ms", NULL};
static const char *const k_axis_names[] = {NULL, "lx", "ly", "rx", "ry", "lt", "rt"};

static giii_err_t parse(giii_input_profile_t *p, const giii_json_t *j, char *why, size_t len)
{
    TRY(only_keys(j, 0, k_top, "profile", why, len));
    uint32_t schema = 0;
    if (giii_json_u32(j, giii_json_find(j, 0, "schema"), &schema) != GIII_OK || schema != 1) {
        return bad(why, len, "profile: unsupported schema (expected 1)");
    }
    int t = giii_json_find(j, 0, "name");
    if (t < 0 || giii_json_str(j, t, p->name, sizeof(p->name)) != GIII_OK || p->name[0] == '\0') {
        return bad(why, len, "profile.name must be a string of 1..31 bytes");
    }
    t = giii_json_find(j, 0, "app");
    if (t >= 0 && giii_json_str(j, t, p->app, sizeof(p->app)) != GIII_OK) {
        return bad(why, len, "profile.app must be a package id");
    }
    TRY(opt_class(j, 0, &p->device_class, "profile", why, len));
    uint32_t v = 0;
    TRY(opt_u32(j, 0, "vid", 0xFFFF, &v, "profile", why, len));
    p->vid = (uint16_t)v;
    v = 0;
    TRY(opt_u32(j, 0, "pid", 0xFFFF, &v, "profile", why, len));
    p->pid = (uint16_t)v;

    int arr = giii_json_find(j, 0, "actions");
    if (arr < 0 || j->toks[arr].type != GIII_JSON_ARRAY ||
        j->toks[arr].count > GIII_INPUT_MAX_ACTIONS) {
        return bad(why, len, "profile.actions must be an array of at most %d names",
                   GIII_INPUT_MAX_ACTIONS);
    }
    for (uint32_t i = 0; i < j->toks[arr].count; i++) {
        char name[GIII_INPUT_ACTION_NAME];
        int e = giii_json_index(j, arr, i);
        if (giii_json_str(j, e, name, sizeof(name)) != GIII_OK || !valid_action_name(name)) {
            return bad(why, len, "profile.actions[%u]: names are 1..15 of [a-z0-9_.-]",
                       (unsigned)i);
        }
        if (giii_input_profile_find_action(p, name) != 0) {
            return bad(why, len, "profile.actions: \"%s\" is declared twice", name);
        }
        giii_input_profile_action(p, name);
    }

    arr = giii_json_find(j, 0, "bindings");
    if (arr >= 0) {
        if (j->toks[arr].type != GIII_JSON_ARRAY || j->toks[arr].count > GIII_INPUT_MAX_BINDINGS) {
            return bad(why, len, "profile.bindings must be an array of at most %d",
                       GIII_INPUT_MAX_BINDINGS);
        }
        for (uint32_t i = 0; i < j->toks[arr].count; i++) {
            char where[24];
            (void)snprintf(where, sizeof(where), "bindings[%u]", (unsigned)i);
            int o = giii_json_index(j, arr, i);
            TRY(only_keys(j, o, k_bind, where, why, len));
            giii_binding_t *b = &p->bind[p->nbind];
            char in[24];
            int it = giii_json_find(j, o, "input");
            if (it < 0 || giii_json_str(j, it, in, sizeof(in)) != GIII_OK) {
                return bad(why, len, "%s.input is required", where);
            }
            b->code = giii_input_code_from_name(in);
            if (b->code == 0) {
                return bad(why, len, "%s.input: unknown input \"%s\"", where, in);
            }
            if (giii_json_find(j, o, "action") < 0) {
                return bad(why, len, "%s.action is required", where);
            }
            TRY(opt_action(j, o, "action", p, &b->action, where, why, len));
            TRY(opt_action(j, o, "long_action", p, &b->long_action, where, why, len));
            bool rep = false;
            TRY(opt_bool(j, o, "repeat", &rep, where, why, len));
            b->flags = rep ? GIII_INPUT_BIND_REPEAT : 0;
            TRY(opt_class(j, o, &b->device_class, where, why, len));
            p->nbind++;
        }
    }

    arr = giii_json_find(j, 0, "axes");
    if (arr >= 0) {
        if (j->toks[arr].type != GIII_JSON_ARRAY ||
            j->toks[arr].count > GIII_INPUT_MAX_AXIS_BINDINGS) {
            return bad(why, len, "profile.axes must be an array of at most %d",
                       GIII_INPUT_MAX_AXIS_BINDINGS);
        }
        for (uint32_t i = 0; i < j->toks[arr].count; i++) {
            char where[24];
            (void)snprintf(where, sizeof(where), "axes[%u]", (unsigned)i);
            int o = giii_json_index(j, arr, i);
            TRY(only_keys(j, o, k_axis, where, why, len));
            giii_axis_binding_t *a = &p->axes[p->naxes];
            char name[8];
            int at = giii_json_find(j, o, "axis");
            if (at < 0 || giii_json_str(j, at, name, sizeof(name)) != GIII_OK) {
                return bad(why, len, "%s.axis is required", where);
            }
            for (unsigned k = 1; k < GIII_AXIS_COUNT; k++) {
                if (strcmp(name, k_axis_names[k]) == 0) {
                    a->axis = (uint8_t)k;
                }
            }
            if (a->axis == 0) {
                return bad(why, len, "%s.axis: unknown axis \"%s\"", where, name);
            }
            TRY(opt_action(j, o, "negative", p, &a->action_neg, where, why, len));
            TRY(opt_action(j, o, "positive", p, &a->action_pos, where, why, len));
            TRY(opt_action(j, o, "analog", p, &a->action_analog, where, why, len));
            v = 0;
            TRY(opt_u32(j, o, "dead_zone", 32000, &v, where, why, len));
            a->dead_zone = (uint16_t)v;
            v = 0;
            TRY(opt_u32(j, o, "threshold", 32767, &v, where, why, len));
            a->threshold = (uint16_t)v;
            TRY(opt_bool(j, o, "invert", &a->invert, where, why, len));
            TRY(opt_class(j, o, &a->device_class, where, why, len));
            p->naxes++;
        }
    }

    int rep = giii_json_find(j, 0, "repeat");
    if (rep >= 0) {
        TRY(only_keys(j, rep, k_repeat, "profile.repeat", why, len));
        v = p->repeat_delay_ms;
        TRY(opt_u32(j, rep, "delay_ms", 2000, &v, "repeat", why, len));
        p->repeat_delay_ms = (uint16_t)v;
        v = p->repeat_interval_ms;
        TRY(opt_u32(j, rep, "interval_ms", 1000, &v, "repeat", why, len));
        p->repeat_interval_ms = (uint16_t)v;
    }
    v = p->long_press_ms;
    TRY(opt_u32(j, 0, "long_press_ms", 5000, &v, "profile", why, len));
    p->long_press_ms = (uint16_t)v;
    v = p->debounce_ms;
    TRY(opt_u32(j, 0, "debounce_ms", 100, &v, "profile", why, len));
    p->debounce_ms = (uint16_t)v;
    v = 0;
    TRY(opt_u32(j, 0, "rotation", 3, &v, "profile", why, len));
    p->rotation = (uint8_t)v;
    TRY(opt_bool(j, 0, "left_handed", &p->left_handed, "profile", why, len));
    TRY(opt_bool(j, 0, "follow_finger", &p->follow_finger, "profile", why, len));
    return GIII_OK;
}

giii_err_t giii_input_profile_from_json(giii_input_profile_t *p, const char *json, size_t len,
                                        char *why, size_t why_len)
{
    giii_input_profile_init(p, "");
    /* ~10 KB of tokens: imports are rare, so they come from the heap, not static RAM. */
    giii_json_tok_t *toks = malloc(sizeof(*toks) * PROFILE_TOKS);
    if (toks == NULL) {
        (void)bad(why, why_len, "out of memory");
        return GIII_ERR_NO_MEM;
    }
    giii_json_t j;
    giii_err_t err;
    if (giii_json_parse(&j, json, len, toks, PROFILE_TOKS, 6) != GIII_OK) {
        err = bad(why, why_len, "profile is not valid JSON (byte %u)", (unsigned)j.error_at);
    } else if (toks[0].type != GIII_JSON_OBJECT) {
        err = bad(why, why_len, "profile must be a JSON object");
    } else {
        err = parse(p, &j, why, why_len);
    }
    free(toks);
    if (err == GIII_OK) {
        err = giii_input_profile_validate(p, why, why_len);
    }
    if (err != GIII_OK) {
        giii_input_profile_init(p, "");
    }
    return err;
}
