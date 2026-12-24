/* External hardware (#26): the Bus Broker, hardware profiles, encoders, the device registry. */
#include <stdio.h>
#include <string.h>

#include "giii/bus.h"
#include "giii/hal/i2c.h"
#include "giii/input/input.h"
#include "giii_test.h"

/* --- a fake board: Port A's I2C on the HAL's register fake, GPIO levels, a UART loopback -------
 */

static struct {
    giii_i2c_fake_t i2c;
    giii_i2c_bus_t bus;
    bool level[64];
    uint8_t mode[64];
    int configs;
    bool power;
    int power_switches;
    int recovers;
    uint32_t last_hz;
    uint8_t uart[64];
    size_t uart_n;
    bool uart_open;
    int64_t now;
} f;

static giii_err_t i2c_xfer(void *ctx, uint8_t port, uint32_t hz, uint8_t addr, const uint8_t *w,
                           size_t wn, uint8_t *r, size_t rn, uint32_t timeout_ms)
{
    (void)ctx;
    (void)port;
    f.last_hz = hz;
    return f.bus.xfer(f.bus.ctx, addr, w, wn, r, rn, timeout_ms);
}

static giii_err_t i2c_recover(void *ctx, uint8_t port)
{
    (void)ctx;
    (void)port;
    f.recovers++;
    return f.bus.recover(f.bus.ctx);
}

static giii_err_t gpio_config(void *ctx, int8_t gpio, uint8_t mode)
{
    (void)ctx;
    f.mode[gpio] = mode;
    f.configs++;
    return GIII_OK;
}

static giii_err_t gpio_read(void *ctx, int8_t gpio, bool *level)
{
    (void)ctx;
    *level = f.level[gpio];
    return GIII_OK;
}

static giii_err_t gpio_write(void *ctx, int8_t gpio, bool level)
{
    (void)ctx;
    if (f.mode[gpio] != GIII_GPIO_OUT) {
        return GIII_ERR_STATE;
    }
    f.level[gpio] = level;
    return GIII_OK;
}

static giii_err_t uart_open(void *ctx, uint8_t port, uint32_t baud)
{
    (void)ctx;
    (void)port;
    (void)baud;
    f.uart_open = true;
    return GIII_OK;
}

static void uart_close(void *ctx, uint8_t port)
{
    (void)ctx;
    (void)port;
    f.uart_open = false;
}

static giii_err_t uart_write(void *ctx, uint8_t port, const uint8_t *d, size_t n)
{
    (void)ctx;
    (void)port;
    if (f.uart_n + n > sizeof(f.uart)) {
        return GIII_ERR_NO_SPACE;
    }
    memcpy(f.uart + f.uart_n, d, n); /* TX wired to RX */
    f.uart_n += n;
    return GIII_OK;
}

static size_t uart_read(void *ctx, uint8_t port, uint8_t *d, size_t cap)
{
    (void)ctx;
    (void)port;
    size_t n = f.uart_n < cap ? f.uart_n : cap;
    memcpy(d, f.uart, n);
    memmove(f.uart, f.uart + n, f.uart_n - n);
    f.uart_n -= n;
    return n;
}

static giii_err_t power(void *ctx, bool on)
{
    (void)ctx;
    f.power = on;
    f.power_switches++;
    return GIII_OK;
}

static int64_t now_us(void *ctx)
{
    (void)ctx;
    return f.now;
}

static const giii_bus_ops_t ops = {i2c_xfer,   i2c_recover, gpio_config, gpio_read,
                                   gpio_write, uart_open,   uart_close,  uart_write,
                                   uart_read,  power,       now_us,      NULL};

static giii_bus_t bus;

static void board(bool hardware_test)
{
    memset(&f, 0, sizeof(f));
    giii_i2c_fake_init(&f.i2c, &f.bus);
    f.i2c.recover_fixes_stuck = true;
    giii_i2c_fake_dev_t *light = giii_i2c_fake_add(&f.i2c, 0x23); /* a BH1750-like sensor */
    light->regs[0] = 0x12;
    light->regs[1] = 0x34;
    (void)giii_i2c_fake_add(&f.i2c, 0x40);
    uint8_t n;
    const giii_bus_port_t *ports = giii_bus_ports_cores3(hardware_test, &n);
    giii_bus_init(&bus, &ops, ports, n, 500);
}

static void test_pocket_pad_keeps_ports(void)
{
    board(false);
    uint8_t n;
    const giii_bus_port_t *ports = giii_bus_ports_cores3_pad(false, true, &n);
    giii_bus_init(&bus, &ops, ports, n, 500);
    giii_bus_handle_t h;
    char why[160];
    giii_bus_req_t q = {.port = "B", .fn = GIII_BUSFN_GPIO, .pins = 1};
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_DENIED &&
          strstr(why, "Pocket pad") != NULL);
    q.pins = 2;
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_DENIED);
    q = (giii_bus_req_t){.port = "C", .fn = GIII_BUSFN_UART, .baud = 9600};
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_DENIED);
    /* Port A is not on the pad */
    q = (giii_bus_req_t){.port = "A", .fn = GIII_BUSFN_GPIO, .pins = 1};
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_OK);
    /* without the pad, Port B is free again */
    ports = giii_bus_ports_cores3_pad(false, false, &n);
    giii_bus_init(&bus, &ops, ports, n, 500);
    q = (giii_bus_req_t){.port = "B", .fn = GIII_BUSFN_GPIO, .pins = 3};
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_OK);
}

static giii_bus_req_t i2c_req(uint8_t addr, uint32_t hz)
{
    return (giii_bus_req_t){
        .port = "A", .fn = GIII_BUSFN_I2C, .addrs = {addr}, .naddr = 1, .hz = hz};
}

static void test_catalogue_and_reserved(void)
{
    board(true);
    giii_bus_handle_t h;
    char why[160];
    /* the internal bus is not a connector: nothing can name it */
    giii_bus_req_t q = {.port = "internal", .fn = GIII_BUSFN_I2C, .addrs = {0x34}, .naddr = 1};
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_NOT_FOUND);
    q.port = "";
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_NOT_FOUND);
    q.port = NULL;
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_NOT_FOUND);
    /* what a port does not have */
    q = (giii_bus_req_t){.port = "B", .fn = GIII_BUSFN_I2C, .addrs = {0x23}, .naddr = 1};
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    q = (giii_bus_req_t){.port = "B", .fn = GIII_BUSFN_UART, .baud = 9600};
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    /* the hardware-test build keeps GPIO9 for its measurement marker */
    q = (giii_bus_req_t){.port = "B", .fn = GIII_BUSFN_GPIO, .pins = 2};
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_DENIED &&
          strstr(why, "measurement marker") != NULL);
    q.pins = 1;
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_OK);
    /* no blind scans: addresses are named, and the reserved ones are refused */
    q = (giii_bus_req_t){.port = "A", .fn = GIII_BUSFN_I2C};
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    q = i2c_req(0x78, 0);
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    q = i2c_req(0x23, 1000000);
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    q = i2c_req(0x23, 0);
    q.timeout_ms = 5000;
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK(bus.refused >= 9);
}

static void test_conflicts_and_power(void)
{
    board(false);
    giii_bus_handle_t a, b2, c;
    char why[160];
    giii_bus_req_t q = i2c_req(0x23, 400000);
    q.power_ma = 100;
    CHECK(giii_bus_open(&bus, 1, &q, &a, why, sizeof(why)) == GIII_OK);
    CHECK(f.power && f.power_switches == 1); /* 5 V on for the first user */
    /* the same address from another app: refused; another address: shared, at the slower clock */
    q = i2c_req(0x23, 100000);
    CHECK(giii_bus_open(&bus, 2, &q, &b2, why, sizeof(why)) == GIII_ERR_BUSY &&
          strstr(why, "0x23") != NULL);
    q = i2c_req(0x40, 100000);
    q.power_ma = 300;
    CHECK(giii_bus_open(&bus, 2, &q, &b2, why, sizeof(why)) == GIII_OK);
    CHECK(bus.port_hz[0] == 100000);
    /* the 5 V budget */
    q = (giii_bus_req_t){.port = "B", .fn = GIII_BUSFN_GPIO, .pins = 1, .power_ma = 200};
    CHECK(giii_bus_open(&bus, 3, &q, &c, why, sizeof(why)) == GIII_ERR_QUOTA);
    /* one function per port, one owner per pin */
    q = (giii_bus_req_t){.port = "A", .fn = GIII_BUSFN_GPIO, .pins = 1};
    CHECK(giii_bus_open(&bus, 3, &q, &c, why, sizeof(why)) == GIII_ERR_BUSY);
    q = (giii_bus_req_t){.port = "B",
                         .fn = GIII_BUSFN_GPIO,
                         .pins = 3,
                         .modes = {GIII_GPIO_IN_PULLUP, GIII_GPIO_OUT}};
    CHECK(giii_bus_open(&bus, 3, &q, &c, why, sizeof(why)) == GIII_OK);
    CHECK(f.mode[8] == GIII_GPIO_IN_PULLUP && f.mode[9] == GIII_GPIO_OUT);
    giii_bus_handle_t d;
    q = (giii_bus_req_t){.port = "B", .fn = GIII_BUSFN_GPIO, .pins = 2};
    CHECK(giii_bus_open(&bus, 4, &q, &d, why, sizeof(why)) == GIII_ERR_BUSY);
    /* closing: the clock goes back up, the 5 V goes off with the last user */
    CHECK(giii_bus_close(&bus, 2, b2) == GIII_OK);
    CHECK(bus.port_hz[0] == 400000 && f.power);
    CHECK(giii_bus_close(&bus, 2, b2) == GIII_ERR_STALE_HANDLE);
    CHECK(giii_bus_close(&bus, 9, a) == GIII_ERR_STALE_HANDLE); /* not yours */
    giii_bus_release_owner(&bus, 1);
    CHECK(!f.power && bus.power_used_ma == 0);
    giii_bus_release_owner(&bus, 3);
    CHECK(f.mode[8] == GIII_GPIO_IN && f.mode[9] == GIII_GPIO_IN); /* pins back to inputs */
}

static void test_transactions_and_faults(void)
{
    board(false);
    giii_bus_handle_t h;
    char why[160];
    giii_bus_req_t q = i2c_req(0x23, 0);
    q.addrs[1] = 0x29;
    q.naddr = 2;
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_OK);
    uint8_t reg = 0, out[2] = {0};
    CHECK(giii_bus_i2c(&bus, 1, h, 0x23, &reg, 1, out, 2) == GIII_OK);
    CHECK(out[0] == 0x12 && out[1] == 0x34);
    /* only its own addresses, bounded sizes, not someone else's handle */
    CHECK(giii_bus_i2c(&bus, 1, h, 0x40, &reg, 1, out, 2) == GIII_ERR_DENIED);
    static uint8_t big[GIII_BUS_XFER_MAX + 1];
    CHECK(giii_bus_i2c(&bus, 1, h, 0x23, big, sizeof(big), NULL, 0) == GIII_ERR_INVALID_ARG);
    CHECK(giii_bus_i2c(&bus, 2, h, 0x23, &reg, 1, out, 2) == GIII_ERR_STALE_HANDLE);
    /* a flood is cut at the rate budget, and the next second is fine again */
    giii_err_t e = GIII_OK;
    int ok = 0;
    for (int i = 0; i < 500 && e == GIII_OK; i++) {
        e = giii_bus_i2c(&bus, 1, h, 0x23, &reg, 1, out, 1);
        ok += e == GIII_OK;
    }
    CHECK(e == GIII_ERR_QUOTA && ok < GIII_BUS_RATE);
    f.now += 1000001;
    CHECK(giii_bus_i2c(&bus, 1, h, 0x23, &reg, 1, out, 1) == GIII_OK);
    /* clock stretching past the timeout / a stuck bus: recovered, the next try works */
    giii_i2c_fake_get(&f.i2c, 0x23)->stuck = true;
    CHECK(giii_bus_i2c(&bus, 1, h, 0x23, &reg, 1, out, 1) == GIII_ERR_TIMEOUT && f.recovers == 1);
    CHECK(giii_bus_i2c(&bus, 1, h, 0x23, &reg, 1, out, 1) == GIII_OK);
    /* a device that does not answer (unplugged): gone after a few tries, with the reason */
    giii_i2c_fake_get(&f.i2c, 0x23)->nack = true;
    for (int i = 0; i < GIII_BUS_FAILS_GONE; i++) {
        CHECK(giii_bus_i2c(&bus, 1, h, 0x23, &reg, 1, out, 1) != GIII_OK);
    }
    CHECK(giii_bus_i2c(&bus, 1, h, 0x23, &reg, 1, out, 1) == GIII_ERR_UNAVAILABLE);
    const giii_bus_lease_t *l = giii_bus_lease(&bus, 1, h);
    CHECK(l != NULL && l->gone && strstr(l->why, "NACK") != NULL);
    /* closing and opening again recovers once it is back */
    giii_i2c_fake_get(&f.i2c, 0x23)->nack = false;
    CHECK(giii_bus_close(&bus, 1, h) == GIII_OK);
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_OK);
    CHECK(giii_bus_i2c(&bus, 1, h, 0x23, &reg, 1, out, 1) == GIII_OK);
    /* the 5 V switched off / sleep / an OS update: every lease is gone */
    giii_bus_all_gone(&bus, "the ports were switched off");
    CHECK(giii_bus_i2c(&bus, 1, h, 0x23, &reg, 1, out, 1) == GIII_ERR_UNAVAILABLE);
    giii_bus_release_owner(&bus, 1);

    /* GPIO and UART */
    q = (giii_bus_req_t){
        .port = "B", .fn = GIII_BUSFN_GPIO, .pins = 3, .modes = {GIII_GPIO_IN, GIII_GPIO_OUT}};
    CHECK(giii_bus_open(&bus, 1, &q, &h, why, sizeof(why)) == GIII_OK);
    f.level[8] = true;
    bool lv = false;
    CHECK(giii_bus_gpio_read(&bus, 1, h, 1, &lv) == GIII_OK && lv);
    CHECK(giii_bus_gpio_write(&bus, 1, h, 2, true) == GIII_OK && f.level[9]);
    CHECK(giii_bus_gpio_write(&bus, 1, h, 3, true) == GIII_ERR_DENIED);
    CHECK(giii_bus_i2c(&bus, 1, h, 0x23, &reg, 1, out, 1) == GIII_ERR_INVALID_ARG);
    giii_bus_handle_t u;
    q = (giii_bus_req_t){.port = "C", .fn = GIII_BUSFN_UART, .baud = 9600};
    CHECK(giii_bus_open(&bus, 2, &q, &u, why, sizeof(why)) == GIII_OK && f.uart_open);
    CHECK(giii_bus_uart_write(&bus, 2, u, (const uint8_t *)"hi", 2) == GIII_OK);
    uint8_t rx[8];
    CHECK(giii_bus_uart_read(&bus, 2, u, rx, sizeof(rx)) == 2 && rx[0] == 'h');
    q.baud = 9;
    giii_bus_handle_t u2;
    CHECK(giii_bus_open(&bus, 3, &q, &u2, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    giii_bus_release_owner(&bus, 2);
    CHECK(!f.uart_open);
}

/* --- hardware.json
 * -------------------------------------------------------------------------------- */

static bool installed(void *ctx, const char *id)
{
    (void)ctx;
    return strcmp(id, "dev.giiicon.drivers.bh1750") == 0;
}

static giii_err_t hw(const char *json, giii_hw_profile_t *p, char *why, size_t n)
{
    return giii_hw_parse(&bus, json, strlen(json), installed, NULL, p, why, n);
}

static void test_hardware_profiles(void)
{
    board(false);
    static giii_hw_profile_t p;
    char why[200];
    const char *good =
        "{\"schema\": 1, \"ports\": {"
        "\"A\": {\"use\": \"i2c\", \"clock_hz\": 100000, \"power\": true, \"devices\": ["
        "  {\"name\": \"light\", \"address\": 35, \"driver\": \"dev.giiicon.drivers.bh1750\","
        "   \"ma\": 1}]},"
        "\"B\": {\"use\": \"gpio\", \"inputs\": [{\"button\": \"A\", \"pin\": 1},"
        "  {\"button\": \"B\", \"pin\": 2, \"pull\": \"down\", \"active\": \"high\"}]},"
        "\"C\": {\"use\": \"gpio\", \"inputs\": [{\"encoder\": [\"RIGHT\", \"LEFT\"],"
        "  \"pins\": [1, 2]}]}}}";
    CHECK(hw(good, &p, why, sizeof(why)) == GIII_OK);
    CHECK(p.ndev == 1 && p.dev[0].addr == 0x23 && p.use[0] == GIII_BUSFN_I2C && p.power[0]);
    CHECK(p.nin == 3 && p.in[0].code == GIII_BTN_A && p.in[0].active_low);
    CHECK(p.in[1].pull == GIII_GPIO_IN_PULLDOWN && !p.in[1].active_low);
    CHECK(p.in[2].kind == GIII_HWIN_ENCODER && p.in[2].code == GIII_BTN_RIGHT &&
          p.in[2].pin_b == 2);
    static const struct {
        const char *json;
        const char *says;
    } refused[] = {
        {"{\"schema\": 1, \"ports\": {\"D\": {\"use\": \"gpio\"}}}", "no Port D"},
        {"{\"schema\": 1, \"ports\": {\"B\": {\"use\": \"i2c\"}}}", "cannot be used"},
        {"{\"schema\": 1, \"ports\": {\"A\": {\"use\": \"i2c\", \"devices\": [{\"address\": 35,"
         " \"logic_mv\": 5000}]}}}",
         "level shifter"},
        {"{\"schema\": 1, \"ports\": {\"A\": {\"use\": \"i2c\", \"devices\": [{\"address\": 35},"
         " {\"address\": 35}]}}}",
         "two devices"},
        {"{\"schema\": 1, \"ports\": {\"B\": {\"use\": \"gpio\", \"inputs\": [{\"button\": \"A\","
         " \"pin\": 1}, {\"button\": \"B\", \"pin\": 1}]}}}",
         "used twice"},
        {"{\"schema\": 1, \"ports\": {\"B\": {\"use\": \"gpio\", \"inputs\": [{\"button\":"
         " \"HOME\", \"pin\": 1}]}}}",
         "power key"},
        {"{\"schema\": 1, \"ports\": {\"A\": {\"use\": \"i2c\", \"devices\": [{\"address\": 35,"
         " \"driver\": \"dev.x.missing\"}]}}}",
         "not installed"},
        {"{\"schema\": 1, \"ports\": {\"A\": {\"use\": \"i2c\", \"power\": true, \"devices\":"
         " [{\"address\": 35, \"ma\": 600}]}}}",
         "draw 600 mA"},
        {"{\"schema\": 1, \"ports\": {\"A\": {\"use\": \"i2c\", \"script\": \"x\"}}}",
         "unknown key script"},
        {"{\"schema\": 1, \"ports\": {\"A\": {\"use\": \"i2c\", \"clock_hz\": 3000000}}}",
         "clock_hz"},
        {"{\"schema\": 1, \"ports\": {\"B\": {\"use\": \"gpio\", \"inputs\": [{\"button\": \"A\","
         " \"pin\": 3}]}}}",
         "pins 1 and 2"},
        {"{\"schema\": 1}", "needs \"ports\""},
        {"[1]", "not a JSON object"},
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        why[0] = '\0';
        giii_err_t e = hw(refused[i].json, &p, why, sizeof(why));
        if (e == GIII_OK || strstr(why, refused[i].says) == NULL) {
            fprintf(stderr, "  #%zu: %s / %s\n", i, giii_err_name(e), why);
        }
        CHECK(e != GIII_OK && strstr(why, refused[i].says) != NULL);
    }
    CHECK(hw("{\"schema\": 2, \"ports\": {}}", &p, why, sizeof(why)) == GIII_ERR_INCOMPATIBLE);
    /* the hardware-test build: Port B pin 2 is not there */
    board(true);
    CHECK(hw("{\"schema\": 1, \"ports\": {\"B\": {\"use\": \"gpio\", \"inputs\": [{\"button\":"
             " \"A\", \"pin\": 2}]}}}",
             &p, why, sizeof(why)) != GIII_OK &&
          strstr(why, "measurement marker") != NULL);
}

static void test_encoder(void)
{
    giii_encoder_t e = {0};
    /* clockwise: 00 -> 10 -> 11 -> 01 -> 00 */
    static const bool cw[][2] = {{1, 0}, {1, 1}, {0, 1}, {0, 0}};
    int sum = 0;
    for (int r = 0; r < 3; r++) {
        for (int i = 0; i < 4; i++) {
            sum += giii_encoder_step(&e, cw[i][0], cw[i][1]);
        }
    }
    CHECK(sum == 3);
    for (int r = 0; r < 2; r++) {
        for (int i = 3; i >= 0; i--) {
            sum += giii_encoder_step(&e, cw[(i + 3) % 4][0], cw[(i + 3) % 4][1]);
        }
    }
    CHECK(sum == 1);
    /* contact bounce back and forth: no step */
    for (int i = 0; i < 20; i++) {
        sum += giii_encoder_step(&e, i % 2 == 0, false);
    }
    CHECK(sum == 1);
}

static void test_device_registry(void)
{
    static giii_devreg_t r;
    giii_devreg_init(&r);
    CHECK(giii_devreg_add(&r, GIII_DEVSRC_BUILTIN, "touch", "input.touch", "", 0xffff) >= 0);
    int light = giii_devreg_add(&r, GIII_DEVSRC_PORT, "light", "sensor.light", "lx", 7);
    CHECK(light >= 0);
    CHECK(giii_devreg_add(&r, GIII_DEVSRC_USB, "pad", "input.gamepad", "", 0xffff) >= 0);
    CHECK(giii_devreg_add(&r, GIII_DEVSRC_PORT, "x", "Bad Feature", "", 7) < 0);
    CHECK(giii_devreg_has(&r, "sensor.light") && giii_devreg_has(&r, "input.*"));
    CHECK(!giii_devreg_has(&r, "sensor.co2"));
    float v = 312.5F;
    CHECK(giii_devreg_publish(&r, 7, "sensor.light", &v, 1, 1000) == GIII_OK);
    CHECK(giii_devreg_publish(&r, 8, "sensor.light", &v, 1, 1000) == GIII_ERR_DENIED);
    const giii_devreg_entry_t *e = giii_devreg_find(&r, "sensor.light");
    CHECK(e != NULL && e->value[0] > 312.0F && e->t_us == 1000 && strcmp(e->unit, "lx") == 0);
    /* the provider goes away: so does its feature (optional features show the fallback UI) */
    giii_devreg_drop_provider(&r, 7);
    CHECK(!giii_devreg_has(&r, "sensor.light") && giii_devreg_has(&r, "input.gamepad"));
}

int main(void)
{
    RUN(test_catalogue_and_reserved);
    RUN(test_pocket_pad_keeps_ports);
    RUN(test_conflicts_and_power);
    RUN(test_transactions_and_faults);
    RUN(test_hardware_profiles);
    RUN(test_encoder);
    RUN(test_device_registry);
    TEST_EXIT();
}
