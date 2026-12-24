/* The Bus Broker (#26): leases on the connectors a board really has. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/bus.h"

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

/* --- CoreS3 Lite
 * ---------------------------------------------------------------------------------- */

static const giii_bus_port_t k_cores3[] = {
    /* Port A: its own I2C controller; the internal bus (PMIC, IO expander...) is another one */
    {"A",
     "Port A (red, I2C)",
     1u << GIII_BUSFN_I2C | 1u << GIII_BUSFN_GPIO,
     {1, 2},
     {"SCL", "SDA"},
     3300,
     true,
     0,
     NULL},
    {"B", "Port B (black, GPIO)", 1u << GIII_BUSFN_GPIO, {8, 9}, {"1", "2"}, 3300, true, 0, NULL},
    {"C",
     "Port C (blue, UART)",
     1u << GIII_BUSFN_UART | 1u << GIII_BUSFN_GPIO,
     {18, 17},
     {"RX", "TX"},
     3300,
     true,
     0,
     NULL},
};

const giii_bus_port_t *giii_bus_ports_cores3(bool hardware_test, uint8_t *n)
{
    return giii_bus_ports_cores3_pad(hardware_test, false, n);
}

const giii_bus_port_t *giii_bus_ports_cores3_pad(bool hardware_test, bool pocket_pad, uint8_t *n)
{
    static giii_bus_port_t ports[sizeof(k_cores3) / sizeof(k_cores3[0])];
    memcpy(ports, k_cores3, sizeof(ports));
    if (hardware_test) {
        ports[1].reserved = 1u << 1; /* GPIO9: the measurement marker of that build */
        ports[1].reserved_why = "the measurement marker (hardware-test build)";
    }
    if (pocket_pad) {
        /* Port B: RIGHT (GPIO8), START (GPIO9). Port C: LEFT (GPIO18), B (GPIO17). */
        for (int i = 1; i <= 2; i++) {
            ports[i].reserved = (1u << GIII_BUS_PINS) - 1;
            ports[i].reserved_why = "used by the Pocket pad's buttons";
        }
    }
    *n = (uint8_t)(sizeof(ports) / sizeof(ports[0]));
    return ports;
}

/* --- leases
 * ----------------------------------------------------------------------------------------- */

void giii_bus_init(giii_bus_t *b, const giii_bus_ops_t *ops, const giii_bus_port_t *ports,
                   uint8_t nports, uint16_t power_budget_ma)
{
    memset(b, 0, sizeof(*b));
    b->ops = *ops;
    b->ports = ports;
    b->nports = nports < GIII_BUS_PORTS ? nports : GIII_BUS_PORTS;
    b->power_budget_ma = power_budget_ma;
}

int giii_bus_port_find(const giii_bus_t *b, const char *id)
{
    for (uint8_t i = 0; id != NULL && i < b->nports; i++) {
        if (strcmp(b->ports[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

static int64_t now(const giii_bus_t *b)
{
    return b->ops.now_us != NULL ? b->ops.now_us(b->ops.ctx) : 0;
}

static giii_bus_lease_t *get(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h)
{
    if (h.idx >= GIII_BUS_LEASES) {
        return NULL;
    }
    giii_bus_lease_t *l = &b->l[h.idx];
    return l->used && l->gen == h.gen && l->owner == owner ? l : NULL;
}

const giii_bus_lease_t *giii_bus_lease(const giii_bus_t *b, uint32_t owner, giii_bus_handle_t h)
{
    return get((giii_bus_t *)b, owner, h);
}

static void power_update(giii_bus_t *b)
{
    uint16_t ma = 0;
    bool any = false;
    for (int i = 0; i < GIII_BUS_LEASES; i++) {
        if (b->l[i].used && b->l[i].power_ma > 0 && !b->l[i].gone) {
            ma = (uint16_t)(ma + b->l[i].power_ma);
            any = true;
        }
    }
    b->power_used_ma = ma;
    if (any != b->powered && b->ops.power != NULL) {
        (void)b->ops.power(b->ops.ctx, any);
    }
    b->powered = any;
}

static void port_clock(giii_bus_t *b, uint8_t port)
{
    uint32_t hz = 0;
    for (int i = 0; i < GIII_BUS_LEASES; i++) {
        const giii_bus_lease_t *l = &b->l[i];
        if (l->used && l->port == port && l->fn == GIII_BUSFN_I2C && (hz == 0 || l->hz < hz)) {
            hz = l->hz; /* one wire for everybody: the slowest device sets the pace */
        }
    }
    b->port_hz[port] = hz;
}

static giii_err_t check_req(const giii_bus_t *b, const giii_bus_req_t *q, int p, char *why,
                            size_t n)
{
    const giii_bus_port_t *port = &b->ports[p];
    if (q->fn < GIII_BUSFN_I2C || q->fn > GIII_BUSFN_UART || !(port->fns & (1u << q->fn))) {
        static const char *const fns[] = {"?", "I2C", "GPIO", "UART"};
        return bad(why, n, GIII_ERR_UNSUPPORTED, "%s has no %s", port->name,
                   q->fn <= GIII_BUSFN_UART ? fns[q->fn] : "such function");
    }
    if (q->fn == GIII_BUSFN_I2C) {
        if (q->naddr == 0 || q->naddr > GIII_BUS_ADDRS) {
            return bad(why, n, GIII_ERR_INVALID_ARG,
                       "name the 1..%d I2C addresses you talk to (no bus scans)", GIII_BUS_ADDRS);
        }
        for (uint8_t i = 0; i < q->naddr; i++) {
            if (q->addrs[i] < 0x08 || q->addrs[i] > 0x77) {
                return bad(why, n, GIII_ERR_INVALID_ARG, "I2C address 0x%02x is reserved",
                           q->addrs[i]);
            }
        }
        if (q->hz != 0 && (q->hz < 10000 || q->hz > 400000)) {
            return bad(why, n, GIII_ERR_INVALID_ARG, "I2C clock %u Hz (10 k .. 400 k)",
                       (unsigned)q->hz);
        }
    }
    if (q->fn == GIII_BUSFN_GPIO) {
        if (q->pins == 0 || q->pins >= (1u << GIII_BUS_PINS)) {
            return bad(why, n, GIII_ERR_INVALID_ARG, "%s has pins 1 and 2", port->name);
        }
        for (uint8_t i = 0; i < GIII_BUS_PINS; i++) {
            if ((q->pins & (1u << i)) && q->modes[i] > GIII_GPIO_OUT) {
                return bad(why, n, GIII_ERR_INVALID_ARG, "pin %s: unknown mode",
                           port->pin_names[i]);
            }
        }
    }
    if (q->fn == GIII_BUSFN_UART && (q->baud < 1200 || q->baud > 115200)) {
        return bad(why, n, GIII_ERR_INVALID_ARG, "UART at %u baud (1200 .. 115200)",
                   (unsigned)q->baud);
    }
    uint8_t want = q->fn == GIII_BUSFN_GPIO ? q->pins : (uint8_t)((1u << GIII_BUS_PINS) - 1);
    if (want & port->reserved) {
        return bad(why, n, GIII_ERR_DENIED, "%s pin %s is %s", port->name,
                   port->pin_names[(port->reserved & 1) ? 0 : 1], port->reserved_why);
    }
    if (q->timeout_ms > GIII_BUS_TIMEOUT_MAX) {
        return bad(why, n, GIII_ERR_INVALID_ARG, "timeout up to %d ms", GIII_BUS_TIMEOUT_MAX);
    }
    if (q->power_ma > 0 && !port->five_volt) {
        return bad(why, n, GIII_ERR_UNSUPPORTED, "%s has no 5 V", port->name);
    }
    return GIII_OK;
}

giii_err_t giii_bus_open(giii_bus_t *b, uint32_t owner, const giii_bus_req_t *req,
                         giii_bus_handle_t *out, char *why, size_t why_len)
{
    int p = giii_bus_port_find(b, req->port);
    if (p < 0) {
        b->refused++;
        /* the internal bus and its pins are simply not on the list */
        return bad(why, why_len, GIII_ERR_NOT_FOUND, "no connector \"%s\" on this device",
                   req->port != NULL ? req->port : "");
    }
    giii_err_t err = check_req(b, req, p, why, why_len);
    if (err != GIII_OK) {
        b->refused++;
        return err;
    }
    uint8_t want = req->fn == GIII_BUSFN_GPIO ? req->pins : (uint8_t)((1u << GIII_BUS_PINS) - 1);
    for (int i = 0; i < GIII_BUS_LEASES; i++) {
        const giii_bus_lease_t *l = &b->l[i];
        if (!l->used || l->port != p) {
            continue;
        }
        if (l->fn != req->fn) {
            b->refused++;
            return bad(why, why_len, GIII_ERR_BUSY, "%s is in use for something else",
                       b->ports[p].name);
        }
        if (req->fn == GIII_BUSFN_GPIO && (l->pins & want)) {
            b->refused++;
            return bad(why, why_len, GIII_ERR_BUSY, "%s pin %s is taken", b->ports[p].name,
                       b->ports[p].pin_names[(l->pins & want & 1) ? 0 : 1]);
        }
        if (req->fn == GIII_BUSFN_UART) {
            b->refused++;
            return bad(why, why_len, GIII_ERR_BUSY, "%s's UART is taken", b->ports[p].name);
        }
        for (uint8_t a = 0; req->fn == GIII_BUSFN_I2C && a < req->naddr; a++) {
            for (uint8_t c = 0; c < l->naddr; c++) {
                if (l->addrs[c] == req->addrs[a]) {
                    b->refused++;
                    return bad(why, why_len, GIII_ERR_BUSY,
                               "I2C address 0x%02x on %s is taken by another app", req->addrs[a],
                               b->ports[p].name);
                }
            }
        }
    }
    if (req->power_ma > 0 && b->power_used_ma + req->power_ma > b->power_budget_ma) {
        b->refused++;
        return bad(why, why_len, GIII_ERR_QUOTA, "5 V: %u mA asked, %u of %u mA left",
                   (unsigned)req->power_ma, (unsigned)(b->power_budget_ma - b->power_used_ma),
                   (unsigned)b->power_budget_ma);
    }
    int slot = -1;
    for (int i = 0; i < GIII_BUS_LEASES && slot < 0; i++) {
        slot = !b->l[i].used ? i : -1;
    }
    if (slot < 0) {
        return bad(why, why_len, GIII_ERR_QUOTA, "too many bus leases");
    }
    for (uint8_t i = 0; req->fn == GIII_BUSFN_GPIO && i < GIII_BUS_PINS; i++) {
        if (!(want & (1u << i)) || b->ops.gpio_config == NULL) {
            continue;
        }
        err = b->ops.gpio_config(b->ops.ctx, b->ports[p].gpio[i], req->modes[i]);
        if (err != GIII_OK) {
            return bad(why, why_len, err, "pin %s did not configure", b->ports[p].pin_names[i]);
        }
    }
    if (req->fn == GIII_BUSFN_UART && b->ops.uart_open != NULL) {
        err = b->ops.uart_open(b->ops.ctx, (uint8_t)p, req->baud);
        if (err != GIII_OK) {
            return bad(why, why_len, err, "the UART did not open");
        }
    }
    giii_bus_lease_t *l = &b->l[slot];
    uint16_t gen = (uint16_t)(l->gen + 1);
    memset(l, 0, sizeof(*l));
    l->used = true;
    l->gen = gen;
    l->owner = owner;
    l->port = (uint8_t)p;
    l->fn = req->fn;
    memcpy(l->addrs, req->addrs, sizeof(l->addrs));
    l->naddr = req->naddr;
    l->hz = req->hz ? req->hz : 100000;
    l->timeout_ms = req->timeout_ms ? req->timeout_ms : 20;
    l->baud = req->baud;
    l->pins = req->fn == GIII_BUSFN_GPIO ? want : 0;
    l->power_ma = req->power_ma;
    l->tokens = GIII_BUS_RATE;
    l->refill_at = now(b) + 1000000;
    port_clock(b, (uint8_t)p);
    power_update(b);
    *out = (giii_bus_handle_t){(uint16_t)slot, gen};
    return GIII_OK;
}

static void drop(giii_bus_t *b, giii_bus_lease_t *l)
{
    uint8_t port = l->port, fn = l->fn;
    if (fn == GIII_BUSFN_UART && b->ops.uart_close != NULL) {
        b->ops.uart_close(b->ops.ctx, port);
    }
    for (uint8_t i = 0; fn == GIII_BUSFN_GPIO && i < GIII_BUS_PINS; i++) {
        if ((l->pins & (1u << i)) && b->ops.gpio_config != NULL) {
            (void)b->ops.gpio_config(b->ops.ctx, b->ports[port].gpio[i], GIII_GPIO_IN);
        }
    }
    uint16_t gen = l->gen;
    memset(l, 0, sizeof(*l));
    l->gen = gen; /* old handles stay stale */
    port_clock(b, port);
    power_update(b);
}

giii_err_t giii_bus_close(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h)
{
    giii_bus_lease_t *l = get(b, owner, h);
    if (l == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    drop(b, l);
    return GIII_OK;
}

void giii_bus_release_owner(giii_bus_t *b, uint32_t owner)
{
    for (int i = 0; i < GIII_BUS_LEASES; i++) {
        if (b->l[i].used && b->l[i].owner == owner) {
            drop(b, &b->l[i]);
        }
    }
}

void giii_bus_all_gone(giii_bus_t *b, const char *why)
{
    for (int i = 0; i < GIII_BUS_LEASES; i++) {
        if (b->l[i].used) {
            b->l[i].gone = true;
            (void)snprintf(b->l[i].why, sizeof(b->l[i].why), "%s", why);
        }
    }
    power_update(b);
}

/* --- transactions -------------------------------------------------------------------------------
 */

static giii_err_t gate(giii_bus_t *b, giii_bus_lease_t *l, uint8_t fn)
{
    if (l == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (l->fn != fn) {
        return GIII_ERR_INVALID_ARG;
    }
    if (l->gone) {
        return GIII_ERR_UNAVAILABLE;
    }
    int64_t t = now(b);
    if (t >= l->refill_at) {
        l->tokens = GIII_BUS_RATE;
        l->refill_at = t + 1000000;
    }
    if (l->tokens == 0) {
        return GIII_ERR_QUOTA; /* the bus is shared: no app floods it */
    }
    l->tokens--;
    l->xfers++;
    return GIII_OK;
}

static void failed(giii_bus_t *b, giii_bus_lease_t *l, giii_err_t err)
{
    l->errors++;
    if (err == GIII_ERR_TIMEOUT && b->ops.i2c_recover != NULL) {
        (void)b->ops.i2c_recover(b->ops.ctx, l->port); /* clock a stuck device free */
    }
    if (++l->fails >= GIII_BUS_FAILS_GONE) {
        l->gone = true;
        (void)snprintf(l->why, sizeof(l->why), "%s",
                       err == GIII_ERR_TIMEOUT ? "the device stopped answering (timeout)"
                                               : "the device does not answer (NACK)");
        power_update(b);
    }
}

giii_err_t giii_bus_i2c(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, uint8_t addr,
                        const uint8_t *w, size_t wn, uint8_t *r, size_t rn)
{
    giii_bus_lease_t *l = get(b, owner, h);
    giii_err_t err = gate(b, l, GIII_BUSFN_I2C);
    if (err != GIII_OK) {
        return err;
    }
    bool mine = false;
    for (uint8_t i = 0; i < l->naddr; i++) {
        mine = mine || l->addrs[i] == addr;
    }
    if (!mine) {
        return GIII_ERR_DENIED; /* only the addresses of the lease */
    }
    if (wn > GIII_BUS_XFER_MAX || rn > GIII_BUS_XFER_MAX || (wn == 0 && rn == 0) ||
        (wn > 0 && w == NULL) || (rn > 0 && r == NULL)) {
        return GIII_ERR_INVALID_ARG;
    }
    err = b->ops.i2c_xfer != NULL ? b->ops.i2c_xfer(b->ops.ctx, l->port, b->port_hz[l->port], addr,
                                                    w, wn, r, rn, l->timeout_ms)
                                  : GIII_ERR_UNSUPPORTED;
    if (err == GIII_OK) {
        l->fails = 0;
    } else if (err == GIII_ERR_TIMEOUT || err == GIII_ERR_NOT_FOUND || err == GIII_ERR_IO) {
        failed(b, l, err);
    }
    return err;
}

giii_err_t giii_bus_probe(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, uint8_t addr)
{
    giii_bus_lease_t *l = get(b, owner, h);
    giii_err_t err = gate(b, l, GIII_BUSFN_I2C);
    bool mine = false;
    for (uint8_t i = 0; err == GIII_OK && i < l->naddr; i++) {
        mine = mine || l->addrs[i] == addr;
    }
    if (err != GIII_OK || !mine) {
        return err != GIII_OK ? err : GIII_ERR_DENIED;
    }
    return b->ops.i2c_xfer != NULL ? b->ops.i2c_xfer(b->ops.ctx, l->port, b->port_hz[l->port], addr,
                                                     NULL, 0, NULL, 0, l->timeout_ms)
                                   : GIII_ERR_UNSUPPORTED;
}

static giii_err_t pin_of(const giii_bus_t *b, const giii_bus_lease_t *l, uint8_t pin, int8_t *gpio)
{
    if (pin < 1 || pin > GIII_BUS_PINS || !(l->pins & (1u << (pin - 1)))) {
        return GIII_ERR_DENIED;
    }
    *gpio = b->ports[l->port].gpio[pin - 1];
    return GIII_OK;
}

giii_err_t giii_bus_gpio_read(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, uint8_t pin,
                              bool *level)
{
    giii_bus_lease_t *l = get(b, owner, h);
    giii_err_t err = gate(b, l, GIII_BUSFN_GPIO);
    int8_t g;
    if (err == GIII_OK) {
        err = pin_of(b, l, pin, &g);
    }
    if (err == GIII_OK) {
        err = b->ops.gpio_read != NULL ? b->ops.gpio_read(b->ops.ctx, g, level)
                                       : GIII_ERR_UNSUPPORTED;
    }
    return err;
}

giii_err_t giii_bus_gpio_write(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, uint8_t pin,
                               bool level)
{
    giii_bus_lease_t *l = get(b, owner, h);
    giii_err_t err = gate(b, l, GIII_BUSFN_GPIO);
    int8_t g;
    if (err == GIII_OK) {
        err = pin_of(b, l, pin, &g);
    }
    if (err == GIII_OK) {
        err = b->ops.gpio_write != NULL ? b->ops.gpio_write(b->ops.ctx, g, level)
                                        : GIII_ERR_UNSUPPORTED;
    }
    return err;
}

giii_err_t giii_bus_uart_write(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, const uint8_t *d,
                               size_t n)
{
    giii_bus_lease_t *l = get(b, owner, h);
    giii_err_t err = gate(b, l, GIII_BUSFN_UART);
    if (err == GIII_OK && n > 256) {
        err = GIII_ERR_INVALID_ARG;
    }
    if (err == GIII_OK) {
        err = b->ops.uart_write != NULL ? b->ops.uart_write(b->ops.ctx, l->port, d, n)
                                        : GIII_ERR_UNSUPPORTED;
    }
    return err;
}

size_t giii_bus_uart_read(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, uint8_t *d,
                          size_t cap)
{
    giii_bus_lease_t *l = get(b, owner, h);
    if (gate(b, l, GIII_BUSFN_UART) != GIII_OK || b->ops.uart_read == NULL) {
        return 0;
    }
    return b->ops.uart_read(b->ops.ctx, l->port, d, cap > 256 ? 256 : cap);
}

/* --- encoders
 * ------------------------------------------------------------------------------------- */

int giii_encoder_step(giii_encoder_t *e, bool a, bool b)
{
    /* Gray code transitions: +1 / -1 per valid edge, 0 for a bounce or a skipped state */
    static const int8_t k[16] = {0, -1, 1, 0, 1, 0, 0, -1, -1, 0, 0, 1, 0, 1, -1, 0};
    uint8_t s = (uint8_t)((a ? 2 : 0) | (b ? 1 : 0));
    e->acc = (int8_t)(e->acc + k[(e->state << 2) | s]);
    e->state = s;
    if (e->acc >= 4) {
        e->acc = 0;
        return 1; /* a detent is four edges */
    }
    if (e->acc <= -4) {
        e->acc = 0;
        return -1;
    }
    return 0;
}
