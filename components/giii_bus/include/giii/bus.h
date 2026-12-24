/*
 * External hardware (#26): the Bus Broker, hardware profiles and the logical device registry.
 *
 * Bus Broker. Only the connectors a board really has are listed (CoreS3 Lite: Port A I2C,
 * Port B and C GPIO / UART); the internal I2C bus (PMIC, IO expander, touch, RTC, IMU), the
 * flash / PSRAM / LCD / camera pins are never in the catalogue, so no lease can reach them.
 * A lease names a port, a function, the I2C addresses it talks to (no blind scans), the clock,
 * a timeout, the pins and the 5 V it draws. Transactions are bounded in size and rate; a device
 * that stops answering (NACK, clock stretching past the timeout, a stuck bus) is recovered,
 * then marked gone after a few tries instead of stalling the OS.
 *
 * Hardware profile (hardware.json in a profile package, #24): which port does what, which
 * devices sit there, what they need. Checked against the board before anything is applied:
 * missing ports or pins, reserved pins, 5 V logic on a 3.3 V port, address clashes and the
 * power budget are refused with the reason.
 *
 * Device registry. Built-in, external (bus), USB and BLE devices in one list, and the
 * features providers add ("sensor.light", "input.encoder"); apps look features up as
 * required (no launch without them) or optional (they show another UI).
 *
 * Electrical safety is not something software can guarantee: docs/os/hardware-sdk.md has the
 * wiring, the voltages and currents, and what needs a level shifter.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- the board's connectors ------------------------------------------------------------------ */

typedef enum {
    GIII_BUSFN_I2C = 1,
    GIII_BUSFN_GPIO = 2,
    GIII_BUSFN_UART = 3,
} giii_bus_fn_t;

#define GIII_BUS_PINS 2
#define GIII_BUS_PORTS 4

typedef struct {
    const char *id;   /* "A" */
    const char *name; /* "Port A (red, I2C)" */
    uint8_t fns;      /* bit (1 << giii_bus_fn_t) */
    int8_t gpio[GIII_BUS_PINS];
    const char *pin_names[GIII_BUS_PINS]; /* "SCL", "SDA" / "1", "2" */
    uint16_t logic_mv;                    /* signal level (3300) */
    bool five_volt;                       /* 5 V on the connector (switched, shared) */
    uint8_t reserved;                     /* pins not available in this build (bit = pin) */
    const char *reserved_why;
} giii_bus_port_t;

/* CoreS3 Lite. hardware_test: GPIO9 (Port B pin 2) is the measurement marker in that build. */
const giii_bus_port_t *giii_bus_ports_cores3(bool hardware_test, uint8_t *n);
/*
 * Same, with the Pocket pad on the M-Bus: its buttons use GPIO8/9 (Port B) and GPIO17/18
 * (Port C), so both ports are kept from apps while the pad is on.
 */
const giii_bus_port_t *giii_bus_ports_cores3_pad(bool hardware_test, bool pocket_pad, uint8_t *n);

/* --- the broker --------------------------------------------------------------------------------
 */

typedef enum {
    GIII_GPIO_IN = 0,
    GIII_GPIO_IN_PULLUP = 1,
    GIII_GPIO_IN_PULLDOWN = 2,
    GIII_GPIO_OUT = 3,
} giii_gpio_mode_t;

/* What the broker drives (ESP-IDF on the device, a fake in tests). */
typedef struct {
    giii_err_t (*i2c_xfer)(void *ctx, uint8_t port, uint32_t hz, uint8_t addr, const uint8_t *w,
                           size_t wn, uint8_t *r, size_t rn, uint32_t timeout_ms);
    giii_err_t (*i2c_recover)(void *ctx, uint8_t port);
    giii_err_t (*gpio_config)(void *ctx, int8_t gpio, uint8_t mode);
    giii_err_t (*gpio_read)(void *ctx, int8_t gpio, bool *level);
    giii_err_t (*gpio_write)(void *ctx, int8_t gpio, bool level);
    giii_err_t (*uart_open)(void *ctx, uint8_t port, uint32_t baud);
    void (*uart_close)(void *ctx, uint8_t port);
    giii_err_t (*uart_write)(void *ctx, uint8_t port, const uint8_t *d, size_t n);
    size_t (*uart_read)(void *ctx, uint8_t port, uint8_t *d, size_t cap);
    giii_err_t (*power)(void *ctx, bool on); /* the shared 5 V switch */
    int64_t (*now_us)(void *ctx);
    void *ctx;
} giii_bus_ops_t;

#define GIII_BUS_LEASES 8
#define GIII_BUS_ADDRS 8
#define GIII_BUS_XFER_MAX 64     /* bytes written / read in one transaction */
#define GIII_BUS_RATE 200        /* transactions per second per lease */
#define GIII_BUS_TIMEOUT_MAX 100 /* ms */
#define GIII_BUS_FAILS_GONE 3

typedef struct {
    const char *port; /* "A" */
    uint8_t fn;       /* giii_bus_fn_t */
    uint8_t addrs[GIII_BUS_ADDRS];
    uint8_t naddr;
    uint32_t hz;         /* I2C: 10k..400k (default 100k) */
    uint32_t timeout_ms; /* 1..100 (default 20) */
    uint8_t pins;        /* GPIO: bit = pin of the port */
    uint8_t modes[GIII_BUS_PINS];
    uint32_t baud;     /* UART: 1200..115200 */
    uint16_t power_ma; /* 5 V it draws (0: none) */
} giii_bus_req_t;

typedef struct {
    uint16_t idx, gen;
} giii_bus_handle_t;

typedef struct {
    bool used;
    uint16_t gen;
    uint32_t owner;
    uint8_t port, fn;
    uint8_t addrs[GIII_BUS_ADDRS];
    uint8_t naddr;
    uint32_t hz, timeout_ms, baud;
    uint8_t pins;
    uint16_t power_ma;
    uint32_t tokens;
    int64_t refill_at;
    uint8_t fails;
    bool gone; /* stopped answering, unplugged or unpowered: only close works */
    char why[64];
    uint32_t xfers, errors;
} giii_bus_lease_t;

typedef struct {
    giii_bus_ops_t ops;
    const giii_bus_port_t *ports;
    uint8_t nports;
    giii_bus_lease_t l[GIII_BUS_LEASES];
    uint16_t power_budget_ma, power_used_ma;
    bool powered;
    uint32_t port_hz[GIII_BUS_PORTS]; /* the clock the shared I2C bus runs at (slowest lease) */
    uint32_t refused;
} giii_bus_t;

void giii_bus_init(giii_bus_t *b, const giii_bus_ops_t *ops, const giii_bus_port_t *ports,
                   uint8_t nports, uint16_t power_budget_ma);
int giii_bus_port_find(const giii_bus_t *b, const char *id);
giii_err_t giii_bus_open(giii_bus_t *b, uint32_t owner, const giii_bus_req_t *req,
                         giii_bus_handle_t *out, char *why, size_t why_len);
giii_err_t giii_bus_close(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h);
/* The app ended (exit, crash, uninstall): its leases go, the 5 V too if nobody else needs it. */
void giii_bus_release_owner(giii_bus_t *b, uint32_t owner);
/* The 5 V went off, the board is about to sleep or the OS updates: every lease is gone. */
void giii_bus_all_gone(giii_bus_t *b, const char *why);
const giii_bus_lease_t *giii_bus_lease(const giii_bus_t *b, uint32_t owner, giii_bus_handle_t h);

giii_err_t giii_bus_i2c(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, uint8_t addr,
                        const uint8_t *w, size_t wn, uint8_t *r, size_t rn);
/* Whether something answers at one of the lease's addresses (an address-only write). */
giii_err_t giii_bus_probe(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, uint8_t addr);
giii_err_t giii_bus_gpio_read(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, uint8_t pin,
                              bool *level);
giii_err_t giii_bus_gpio_write(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, uint8_t pin,
                               bool level);
giii_err_t giii_bus_uart_write(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, const uint8_t *d,
                               size_t n);
size_t giii_bus_uart_read(giii_bus_t *b, uint32_t owner, giii_bus_handle_t h, uint8_t *d,
                          size_t cap);

/* --- hardware profiles (hardware.json) -----------------------------------------------------------
 */

#define GIII_HW_DEVICES 8
#define GIII_HW_INPUTS 4

typedef enum { GIII_HWIN_BUTTON = 1, GIII_HWIN_ENCODER = 2 } giii_hw_input_kind_t;

typedef struct {
    uint8_t port;
    uint8_t addr;
    char name[24];
    char driver[65]; /* the package that drives it ("" = any app with the permission) */
    uint16_t ma;
    uint16_t logic_mv;
} giii_hw_device_t;

typedef struct {
    uint8_t kind; /* giii_hw_input_kind_t */
    uint8_t port;
    uint8_t pin, pin_b;    /* encoder: A, B */
    uint16_t code, code_b; /* button code; encoder: clockwise, counter-clockwise */
    bool active_low;
    uint8_t pull; /* giii_gpio_mode_t */
} giii_hw_input_t;

typedef struct {
    uint8_t use[GIII_BUS_PORTS]; /* giii_bus_fn_t, 0 = untouched */
    uint32_t hz[GIII_BUS_PORTS];
    bool power[GIII_BUS_PORTS];
    giii_hw_device_t dev[GIII_HW_DEVICES];
    uint8_t ndev;
    giii_hw_input_t in[GIII_HW_INPUTS];
    uint8_t nin;
    uint16_t total_ma;
} giii_hw_profile_t;

/*
 * Parses and checks hardware.json against the board. installed(ctx, id): whether a driver
 * package is on the device (NULL: not checked). Every refusal names the port, pin or device.
 */
giii_err_t giii_hw_parse(const giii_bus_t *b, const char *json, size_t len,
                         bool (*installed)(void *ctx, const char *id), void *ctx,
                         giii_hw_profile_t *out, char *why, size_t why_len);

/* --- quadrature encoders -------------------------------------------------------------------------
 */

typedef struct {
    uint8_t state;
    int8_t acc;
} giii_encoder_t;

/* A new sample of the two pins; returns +1 for a detent clockwise, -1 counter-clockwise. */
int giii_encoder_step(giii_encoder_t *e, bool a, bool b);

/* --- the logical device registry ----------------------------------------------------------------
 */

typedef enum {
    GIII_DEVSRC_BUILTIN = 0,
    GIII_DEVSRC_PORT = 1,
    GIII_DEVSRC_USB = 2,
    GIII_DEVSRC_BLE = 3,
} giii_devsrc_t;

#define GIII_DEVREG_MAX 24
#define GIII_DEVREG_FEATURE 32

typedef struct {
    bool used;
    uint16_t gen;
    uint8_t source; /* giii_devsrc_t */
    char name[24];
    char feature[GIII_DEVREG_FEATURE]; /* "sensor.light", "input.gamepad", ... */
    char unit[8];
    uint32_t provider; /* the app that provides it (0xffff: the OS) */
    float value[3];
    uint8_t nvalue;
    int64_t t_us;
} giii_devreg_entry_t;

typedef struct {
    giii_devreg_entry_t e[GIII_DEVREG_MAX];
    uint32_t generation;
} giii_devreg_t;

void giii_devreg_init(giii_devreg_t *r);
/* A provider (or the OS) adds a device with a feature. Returns its index, or -1 when full. */
int giii_devreg_add(giii_devreg_t *r, uint8_t source, const char *name, const char *feature,
                    const char *unit, uint32_t provider);
void giii_devreg_remove(giii_devreg_t *r, int idx);
/* A provider ended: everything it provided goes (apps then see the feature as absent). */
void giii_devreg_drop_provider(giii_devreg_t *r, uint32_t provider);
giii_err_t giii_devreg_publish(giii_devreg_t *r, uint32_t provider, const char *feature,
                               const float *v, uint8_t n, int64_t t_us);
/* Some device provides `feature` ("sensor.light"; "input.*" matches any input). */
bool giii_devreg_has(const giii_devreg_t *r, const char *feature);
const giii_devreg_entry_t *giii_devreg_find(const giii_devreg_t *r, const char *feature);

#ifdef __cplusplus
}
#endif
