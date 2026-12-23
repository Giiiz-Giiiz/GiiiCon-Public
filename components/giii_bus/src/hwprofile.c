/*
 * hardware.json (#26): what is plugged into which connector, checked before anything is
 * applied.
 *
 *   {"schema": 1, "ports": {
 *     "A": {"use": "i2c", "clock_hz": 100000, "power": true,
 *           "devices": [{"name": "light", "address": 35, "driver": "dev.x.bh1750",
 *                        "ma": 1, "logic_mv": 3300}]},
 *     "B": {"use": "gpio", "inputs": [{"button": "A", "pin": 1, "pull": "up",
 *                                      "active": "low"}]},
 *     "C": {"use": "gpio", "inputs": [{"encoder": ["RIGHT", "LEFT"], "pins": [1, 2]}]}}}
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/bus.h"
#include "giii/input/input.h"
#include "giii/json.h"

#define MAX_TOKS 300

static giii_err_t bad(char *why, size_t n, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
static giii_err_t bad(char *why, size_t n, const char *fmt, ...)
{
    if (why != NULL && n > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, n, fmt, ap);
        va_end(ap);
    }
    return GIII_ERR_INVALID_ARG;
}

static bool only(const giii_json_t *j, int obj, const char *const *keys, char *bad_key, size_t n)
{
    int t = obj + 1;
    for (uint32_t k = 0; k < j->toks[obj].count; k++) {
        bool known = false;
        for (int i = 0; keys[i] != NULL && !known; i++) {
            known = giii_json_eq(j, t, keys[i]);
        }
        if (!known) {
            (void)giii_json_str(j, t, bad_key, n);
            return false;
        }
        t = (int)j->toks[t + 1].next;
    }
    return true;
}

static uint16_t button_code(const char *name)
{
    static const char *const k[] = {"UP", "DOWN", "LEFT", "RIGHT", "A",      "B",  "X",  "Y", "L",
                                    "R",  "L2",   "R2",   "START", "SELECT", "L3", "R3", NULL};
    for (int i = 0; k[i] != NULL; i++) {
        if (strcmp(k[i], name) == 0) {
            return (uint16_t)(GIII_BTN_UP + i); /* never HOME: it stays the power key's */
        }
    }
    return 0;
}

typedef struct {
    const giii_bus_t *b;
    const giii_json_t *j;
    giii_hw_profile_t *out;
    bool (*installed)(void *ctx, const char *id);
    void *ctx;
    char *why;
    size_t n;
    uint8_t pins_used[GIII_BUS_PORTS];
} hw_ctx_t;

static giii_err_t one_device(hw_ctx_t *c, int p, int d)
{
    static const char *const keys[] = {"name", "address", "driver", "ma", "logic_mv", NULL};
    char k[32] = "";
    const giii_bus_port_t *port = &c->b->ports[p];
    if (c->j->toks[d].type != GIII_JSON_OBJECT || !only(c->j, d, keys, k, sizeof(k))) {
        return bad(c->why, c->n, "%s: device has an unknown key %s", port->name, k);
    }
    if (c->out->ndev == GIII_HW_DEVICES) {
        return bad(c->why, c->n, "more than %d devices", GIII_HW_DEVICES);
    }
    giii_hw_device_t *dev = &c->out->dev[c->out->ndev];
    memset(dev, 0, sizeof(*dev));
    dev->port = (uint8_t)p;
    uint32_t v = 0;
    if (giii_json_u32(c->j, giii_json_find(c->j, d, "address"), &v) != GIII_OK || v < 0x08 ||
        v > 0x77) {
        return bad(c->why, c->n, "%s: a device needs an I2C address 0x08..0x77", port->name);
    }
    dev->addr = (uint8_t)v;
    for (uint8_t i = 0; i < c->out->ndev; i++) {
        if (c->out->dev[i].port == p && c->out->dev[i].addr == dev->addr) {
            return bad(c->why, c->n, "%s: two devices at address 0x%02x", port->name, dev->addr);
        }
    }
    int t = giii_json_find(c->j, d, "name");
    if (t >= 0) {
        (void)giii_json_str(c->j, t, dev->name, sizeof(dev->name));
    }
    t = giii_json_find(c->j, d, "driver");
    if (t >= 0) {
        (void)giii_json_str(c->j, t, dev->driver, sizeof(dev->driver));
        if (c->installed != NULL && !c->installed(c->ctx, dev->driver)) {
            return bad(c->why, c->n, "%s 0x%02x: driver %s is not installed", port->name, dev->addr,
                       dev->driver);
        }
    }
    v = 0;
    t = giii_json_find(c->j, d, "ma");
    if (t >= 0 && (giii_json_u32(c->j, t, &v) != GIII_OK || v > 1000)) {
        return bad(c->why, c->n, "%s 0x%02x: ma is 0..1000", port->name, dev->addr);
    }
    dev->ma = (uint16_t)v;
    v = 3300;
    t = giii_json_find(c->j, d, "logic_mv");
    if (t >= 0 && giii_json_u32(c->j, t, &v) != GIII_OK) {
        return bad(c->why, c->n, "%s 0x%02x: logic_mv is a number", port->name, dev->addr);
    }
    if (v > (uint32_t)port->logic_mv + 300U) {
        /* a 5 V device on 3.3 V pins can damage the board: needs a level shifter */
        return bad(c->why, c->n,
                   "%s 0x%02x: %u mV logic on %u mV pins needs a level shifter (refused)",
                   port->name, dev->addr, (unsigned)v, (unsigned)port->logic_mv);
    }
    dev->logic_mv = (uint16_t)v;
    c->out->total_ma = (uint16_t)(c->out->total_ma + dev->ma);
    c->out->ndev++;
    return GIII_OK;
}

static giii_err_t pin_arg(hw_ctx_t *c, int p, int tok, uint8_t *pin)
{
    const giii_bus_port_t *port = &c->b->ports[p];
    uint32_t v = 0;
    if (tok < 0 || giii_json_u32(c->j, tok, &v) != GIII_OK || v < 1 || v > GIII_BUS_PINS) {
        return bad(c->why, c->n, "%s has pins 1 and 2", port->name);
    }
    if (port->reserved & (1u << (v - 1))) {
        return bad(c->why, c->n, "%s pin %s is %s", port->name, port->pin_names[v - 1],
                   port->reserved_why);
    }
    if (c->pins_used[p] & (1u << (v - 1))) {
        return bad(c->why, c->n, "%s pin %s is used twice", port->name, port->pin_names[v - 1]);
    }
    c->pins_used[p] |= (uint8_t)(1u << (v - 1));
    *pin = (uint8_t)v;
    return GIII_OK;
}

static giii_err_t one_input(hw_ctx_t *c, int p, int d)
{
    static const char *const keys[] = {"button", "encoder", "pin", "pins", "pull", "active", NULL};
    char k[32] = "";
    const giii_bus_port_t *port = &c->b->ports[p];
    if (c->j->toks[d].type != GIII_JSON_OBJECT || !only(c->j, d, keys, k, sizeof(k))) {
        return bad(c->why, c->n, "%s: input has an unknown key %s", port->name, k);
    }
    if (c->out->nin == GIII_HW_INPUTS) {
        return bad(c->why, c->n, "more than %d inputs", GIII_HW_INPUTS);
    }
    giii_hw_input_t *in = &c->out->in[c->out->nin];
    memset(in, 0, sizeof(*in));
    in->port = (uint8_t)p;
    in->active_low = true;
    in->pull = GIII_GPIO_IN_PULLUP;
    char s[16] = "";
    int t = giii_json_find(c->j, d, "pull");
    if (t >= 0) {
        (void)giii_json_str(c->j, t, s, sizeof(s));
        in->pull = strcmp(s, "up") == 0     ? GIII_GPIO_IN_PULLUP
                   : strcmp(s, "down") == 0 ? GIII_GPIO_IN_PULLDOWN
                   : strcmp(s, "none") == 0 ? GIII_GPIO_IN
                                            : 0xFF;
        if (in->pull == 0xFF) {
            return bad(c->why, c->n, "%s: pull is up, down or none", port->name);
        }
    }
    t = giii_json_find(c->j, d, "active");
    if (t >= 0) {
        (void)giii_json_str(c->j, t, s, sizeof(s));
        if (strcmp(s, "low") != 0 && strcmp(s, "high") != 0) {
            return bad(c->why, c->n, "%s: active is low or high", port->name);
        }
        in->active_low = strcmp(s, "low") == 0;
    }
    int bt = giii_json_find(c->j, d, "button"), et = giii_json_find(c->j, d, "encoder");
    if ((bt >= 0) == (et >= 0)) {
        return bad(c->why, c->n, "%s: an input is a button or an encoder", port->name);
    }
    if (bt >= 0) {
        in->kind = GIII_HWIN_BUTTON;
        (void)giii_json_str(c->j, bt, s, sizeof(s));
        in->code = button_code(s);
        if (in->code == 0) {
            return bad(c->why, c->n, "%s: no button \"%s\" (HOME stays the power key)", port->name,
                       s);
        }
        giii_err_t e = pin_arg(c, p, giii_json_find(c->j, d, "pin"), &in->pin);
        if (e != GIII_OK) {
            return e;
        }
    } else {
        in->kind = GIII_HWIN_ENCODER;
        char cw[16] = "", ccw[16] = "";
        if (c->j->toks[et].type != GIII_JSON_ARRAY || c->j->toks[et].count != 2 ||
            giii_json_str(c->j, giii_json_index(c->j, et, 0), cw, sizeof(cw)) != GIII_OK ||
            giii_json_str(c->j, giii_json_index(c->j, et, 1), ccw, sizeof(ccw)) != GIII_OK) {
            return bad(c->why, c->n, "%s: encoder is [clockwise, counter-clockwise]", port->name);
        }
        in->code = button_code(cw);
        in->code_b = button_code(ccw);
        int pt = giii_json_find(c->j, d, "pins");
        if (in->code == 0 || in->code_b == 0 || pt < 0 || c->j->toks[pt].type != GIII_JSON_ARRAY ||
            c->j->toks[pt].count != 2) {
            return bad(c->why, c->n, "%s: encoder needs two buttons and \"pins\": [a, b]",
                       port->name);
        }
        giii_err_t e = pin_arg(c, p, giii_json_index(c->j, pt, 0), &in->pin);
        if (e == GIII_OK) {
            e = pin_arg(c, p, giii_json_index(c->j, pt, 1), &in->pin_b);
        }
        if (e != GIII_OK) {
            return e;
        }
    }
    c->out->nin++;
    return GIII_OK;
}

static giii_err_t one_port(hw_ctx_t *c, int key, int obj)
{
    static const char *const keys[] = {"use",    "clock_hz", "power", "devices",
                                       "inputs", "$comment", NULL};
    char id[8] = "", k[32] = "", use[8] = "";
    (void)giii_json_str(c->j, key, id, sizeof(id));
    int p = giii_bus_port_find(c->b, id);
    if (p < 0) {
        return bad(c->why, c->n, "this device has no Port %s", id);
    }
    const giii_bus_port_t *port = &c->b->ports[p];
    if (c->j->toks[obj].type != GIII_JSON_OBJECT || !only(c->j, obj, keys, k, sizeof(k))) {
        return bad(c->why, c->n, "%s: unknown key %s", port->name, k);
    }
    (void)giii_json_str(c->j, giii_json_find(c->j, obj, "use"), use, sizeof(use));
    uint8_t fn = strcmp(use, "i2c") == 0    ? GIII_BUSFN_I2C
                 : strcmp(use, "gpio") == 0 ? GIII_BUSFN_GPIO
                 : strcmp(use, "uart") == 0 ? GIII_BUSFN_UART
                                            : 0;
    if (fn == 0 || !(port->fns & (1u << fn))) {
        return bad(c->why, c->n, "%s cannot be used as \"%s\"", port->name, use);
    }
    c->out->use[p] = fn;
    uint32_t hz = 100000;
    int t = giii_json_find(c->j, obj, "clock_hz");
    if (t >= 0 && (fn != GIII_BUSFN_I2C || giii_json_u32(c->j, t, &hz) != GIII_OK || hz < 10000 ||
                   hz > 400000)) {
        return bad(c->why, c->n, "%s: clock_hz is for I2C, 10000..400000", port->name);
    }
    c->out->hz[p] = hz;
    t = giii_json_find(c->j, obj, "power");
    if (t >= 0 && giii_json_bool(c->j, t, &c->out->power[p]) != GIII_OK) {
        return bad(c->why, c->n, "%s: power is true or false", port->name);
    }
    if (c->out->power[p] && !port->five_volt) {
        return bad(c->why, c->n, "%s has no 5 V", port->name);
    }
    int dl = giii_json_find(c->j, obj, "devices");
    if (dl >= 0) {
        if (fn != GIII_BUSFN_I2C || c->j->toks[dl].type != GIII_JSON_ARRAY) {
            return bad(c->why, c->n, "%s: devices are a list, on an I2C port", port->name);
        }
        for (uint32_t i = 0; i < c->j->toks[dl].count; i++) {
            giii_err_t e = one_device(c, p, giii_json_index(c->j, dl, i));
            if (e != GIII_OK) {
                return e;
            }
        }
    }
    int il = giii_json_find(c->j, obj, "inputs");
    if (il >= 0) {
        if (fn != GIII_BUSFN_GPIO || c->j->toks[il].type != GIII_JSON_ARRAY) {
            return bad(c->why, c->n, "%s: inputs are a list, on a GPIO port", port->name);
        }
        for (uint32_t i = 0; i < c->j->toks[il].count; i++) {
            giii_err_t e = one_input(c, p, giii_json_index(c->j, il, i));
            if (e != GIII_OK) {
                return e;
            }
        }
    }
    if (fn == GIII_BUSFN_I2C && (port->reserved != 0)) {
        return bad(c->why, c->n, "%s pin %s is %s", port->name,
                   port->pin_names[(port->reserved & 1) ? 0 : 1], port->reserved_why);
    }
    return GIII_OK;
}

giii_err_t giii_hw_parse(const giii_bus_t *b, const char *json, size_t len,
                         bool (*installed)(void *ctx, const char *id), void *ctx,
                         giii_hw_profile_t *out, char *why, size_t why_len)
{
    memset(out, 0, sizeof(*out));
    if (len > 8192) {
        return bad(why, why_len, "hardware.json is over 8 KB");
    }
    giii_json_tok_t *toks = malloc(sizeof(*toks) * MAX_TOKS);
    if (toks == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_json_t j;
    giii_err_t err = GIII_OK;
    static const char *const top[] = {"schema", "ports", "$comment", NULL};
    char k[32] = "";
    uint32_t schema = 0;
    if (giii_json_parse(&j, json, len, toks, MAX_TOKS, 6) != GIII_OK ||
        toks[0].type != GIII_JSON_OBJECT) {
        err = bad(why, why_len, "hardware.json is not a JSON object");
    } else if (!only(&j, 0, top, k, sizeof(k))) {
        err = bad(why, why_len, "hardware.json: unknown key %s", k);
    } else if (giii_json_u32(&j, giii_json_find(&j, 0, "schema"), &schema) != GIII_OK ||
               schema != 1) {
        err = schema > 1 ? GIII_ERR_INCOMPATIBLE : GIII_ERR_INVALID_ARG;
        (void)snprintf(why, why_len, "hardware.json schema %u (this OS reads 1)", (unsigned)schema);
    }
    int ports = err == GIII_OK ? giii_json_find(&j, 0, "ports") : -1;
    if (err == GIII_OK && (ports < 0 || toks[ports].type != GIII_JSON_OBJECT)) {
        err = bad(why, why_len, "hardware.json needs \"ports\"");
    }
    hw_ctx_t c = {
        .b = b, .j = &j, .out = out, .installed = installed, .ctx = ctx, .why = why, .n = why_len};
    int t = ports + 1;
    for (uint32_t i = 0; err == GIII_OK && i < toks[ports].count; i++) {
        err = one_port(&c, t, t + 1);
        t = (int)toks[t + 1].next;
    }
    uint16_t power_ma = 0;
    for (uint8_t i = 0; err == GIII_OK && i < out->ndev; i++) {
        power_ma = (uint16_t)(power_ma + (out->power[out->dev[i].port] ? out->dev[i].ma : 0));
    }
    if (err == GIII_OK && power_ma > b->power_budget_ma) {
        (void)bad(why, why_len, "the devices draw %u mA of 5 V; the ports give %u mA",
                  (unsigned)power_ma, (unsigned)b->power_budget_ma);
        err = GIII_ERR_QUOTA;
    }
    free(toks);
    return err;
}
