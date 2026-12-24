#include "bus_glue.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "giii/hal/drivers.h"
#include "giii/pkg/pkgmgr.h"
#include "sdkconfig.h"
#include "usb_glue.h"

static const char *TAG = "giii.bus";

#define POWER_BUDGET_MA 500  /* design value for BUS_EN; not measured (hw.bus.power) */
#define PORT_A_I2C I2C_NUM_1 /* the internal bus has I2C_NUM_0 */
#define PORT_C_UART UART_NUM_2
#define PROBE_US (2LL * 1000 * 1000)
#define DEBOUNCE_US (5 * 1000)

static struct {
    bus_glue_config_t cfg;
    giii_bus_t bus;
    giii_devreg_t devs;
    /* Port A I2C: opened on first use, closed when the port becomes GPIO */
    i2c_master_bus_handle_t i2c;
    struct {
        uint8_t addr;
        uint32_t hz;
        i2c_master_dev_handle_t h;
    } dev[GIII_BUS_ADDRS * 2];
    uint8_t ndev;
    /* the hardware profile in force */
    giii_hw_profile_t hw;
    char hw_pkg[65];
    giii_bus_handle_t hw_lease[GIII_BUS_PORTS];
    bool hw_leased[GIII_BUS_PORTS];
    uint8_t in_dev;
    bool in_open;
    giii_encoder_t enc[GIII_HW_INPUTS];
    bool btn_state[GIII_HW_INPUTS];
    int64_t btn_since[GIII_HW_INPUTS];
    int dev_entry[GIII_HW_DEVICES];
    int64_t next_probe;
} *s;

/* --- the broker's ops on ESP-IDF ----------------------------------------------------------------
 */

static giii_err_t map(esp_err_t e)
{
    return e == ESP_OK                               ? GIII_OK
           : e == ESP_ERR_TIMEOUT                    ? GIII_ERR_TIMEOUT
           : e == ESP_ERR_NOT_FOUND || e == ESP_FAIL ? GIII_ERR_NOT_FOUND
                                                     : GIII_ERR_IO;
}

static void i2c_close(void)
{
    for (uint8_t i = 0; i < s->ndev; i++) {
        (void)i2c_master_bus_rm_device(s->dev[i].h);
    }
    s->ndev = 0;
    if (s->i2c != NULL) {
        (void)i2c_del_master_bus(s->i2c);
        s->i2c = NULL;
    }
}

static i2c_master_dev_handle_t i2c_dev(uint8_t addr, uint32_t hz)
{
    if (s->i2c == NULL) {
        const giii_bus_port_t *a = &s->bus.ports[0];
        i2c_master_bus_config_t c = {.i2c_port = PORT_A_I2C,
                                     .sda_io_num = a->gpio[1],
                                     .scl_io_num = a->gpio[0],
                                     .clk_source = I2C_CLK_SRC_DEFAULT,
                                     .glitch_ignore_cnt = 7,
                                     .flags.enable_internal_pullup = true};
        if (i2c_new_master_bus(&c, &s->i2c) != ESP_OK) {
            return NULL;
        }
    }
    for (uint8_t i = 0; i < s->ndev; i++) {
        if (s->dev[i].addr == addr) {
            if (s->dev[i].hz == hz) {
                return s->dev[i].h;
            }
            (void)i2c_master_bus_rm_device(s->dev[i].h); /* the shared clock changed */
            s->dev[i] = s->dev[--s->ndev];
            break;
        }
    }
    if (s->ndev == sizeof(s->dev) / sizeof(s->dev[0])) {
        (void)i2c_master_bus_rm_device(s->dev[0].h);
        s->dev[0] = s->dev[--s->ndev];
    }
    i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = hz};
    i2c_master_dev_handle_t h;
    if (i2c_master_bus_add_device(s->i2c, &dc, &h) != ESP_OK) {
        return NULL;
    }
    s->dev[s->ndev].addr = addr;
    s->dev[s->ndev].hz = hz;
    s->dev[s->ndev++].h = h;
    return h;
}

static giii_err_t i2c_xfer(void *ctx, uint8_t port, uint32_t hz, uint8_t addr, const uint8_t *w,
                           size_t wn, uint8_t *r, size_t rn, uint32_t timeout_ms)
{
    (void)ctx;
    if (port != 0) {
        return GIII_ERR_UNSUPPORTED;
    }
    if (wn == 0 && rn == 0) {
        if (s->i2c == NULL && i2c_dev(addr, hz) == NULL) {
            return GIII_ERR_IO;
        }
        return map(i2c_master_probe(s->i2c, addr, (int)timeout_ms));
    }
    i2c_master_dev_handle_t h = i2c_dev(addr, hz);
    if (h == NULL) {
        return GIII_ERR_IO;
    }
    esp_err_t e = rn == 0   ? i2c_master_transmit(h, w, wn, (int)timeout_ms)
                  : wn == 0 ? i2c_master_receive(h, r, rn, (int)timeout_ms)
                            : i2c_master_transmit_receive(h, w, wn, r, rn, (int)timeout_ms);
    return map(e);
}

static giii_err_t i2c_recover(void *ctx, uint8_t port)
{
    (void)ctx;
    return port == 0 && s->i2c != NULL ? map(i2c_master_bus_reset(s->i2c)) : GIII_ERR_STATE;
}

static giii_err_t gpio_cfg(void *ctx, int8_t gpio, uint8_t mode)
{
    (void)ctx;
    if (gpio == s->bus.ports[0].gpio[0] || gpio == s->bus.ports[0].gpio[1]) {
        i2c_close(); /* Port A leaves I2C for GPIO */
    }
    gpio_config_t c = {.pin_bit_mask = 1ULL << gpio,
                       .mode = mode == GIII_GPIO_OUT ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT,
                       .pull_up_en = mode == GIII_GPIO_IN_PULLUP,
                       .pull_down_en = mode == GIII_GPIO_IN_PULLDOWN,
                       .intr_type = GPIO_INTR_DISABLE};
    return map(gpio_config(&c));
}

static giii_err_t gpio_rd(void *ctx, int8_t gpio, bool *level)
{
    (void)ctx;
    *level = gpio_get_level(gpio) != 0;
    return GIII_OK;
}

static giii_err_t gpio_wr(void *ctx, int8_t gpio, bool level)
{
    (void)ctx;
    return map(gpio_set_level(gpio, level ? 1 : 0));
}

static giii_err_t uart_op(void *ctx, uint8_t port, uint32_t baud)
{
    (void)ctx;
    const giii_bus_port_t *p = &s->bus.ports[port];
    uart_config_t c = {.baud_rate = (int)baud,
                       .data_bits = UART_DATA_8_BITS,
                       .parity = UART_PARITY_DISABLE,
                       .stop_bits = UART_STOP_BITS_1,
                       .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
                       .source_clk = UART_SCLK_DEFAULT};
    esp_err_t e = uart_driver_install(PORT_C_UART, 512, 512, 0, NULL, 0);
    if (e == ESP_OK) {
        e = uart_param_config(PORT_C_UART, &c);
    }
    if (e == ESP_OK) {
        e = uart_set_pin(PORT_C_UART, p->gpio[1], p->gpio[0], UART_PIN_NO_CHANGE,
                         UART_PIN_NO_CHANGE);
    }
    return map(e);
}

static void uart_cl(void *ctx, uint8_t port)
{
    (void)ctx;
    (void)port;
    (void)uart_driver_delete(PORT_C_UART);
}

static giii_err_t uart_wr(void *ctx, uint8_t port, const uint8_t *d, size_t n)
{
    (void)ctx;
    (void)port;
    return uart_write_bytes(PORT_C_UART, d, n) == (int)n ? GIII_OK : GIII_ERR_IO;
}

static size_t uart_rd(void *ctx, uint8_t port, uint8_t *d, size_t cap)
{
    (void)ctx;
    (void)port;
    int n = uart_read_bytes(PORT_C_UART, d, (uint32_t)cap, 0);
    return n > 0 ? (size_t)n : 0;
}

static giii_err_t power(void *ctx, bool on)
{
    (void)ctx;
    giii_err_t e = giii_aw9523_set(&s->cfg.board->dev[GIII_HW_IOEXP], 0, GIII_AW9523_P0_BUS_EN, on);
    ESP_LOGI(TAG, "5 V to the ports %s (%s)", on ? "on" : "off", giii_err_name(e));
    return e;
}

static int64_t now_us(void *ctx)
{
    (void)ctx;
    return esp_timer_get_time();
}

/* --- the hardware profile in force
 * ---------------------------------------------------------------- */

static bool installed(void *ctx, const char *id)
{
    (void)ctx;
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    return pm != NULL && giii_pkgmgr_find(pm, id) != NULL;
}

static giii_err_t read_hw(const char *pkg, giii_hw_profile_t *out, char *why, size_t n)
{
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    const giii_pkgrec_t *r = pm != NULL ? giii_pkgmgr_find(pm, pkg) : NULL;
    if (r == NULL) {
        (void)snprintf(why, n, "not installed");
        return GIII_ERR_NOT_FOUND;
    }
    char path[200];
    (void)snprintf(path, sizeof(path), "/packages/%s/%s/hardware.json", r->id, r->dir);
    int fd = pm->fs->open(pm->fs->ctx, path, GIII_FS_READ);
    if (fd < 0) {
        (void)snprintf(why, n, "no hardware.json");
        return GIII_ERR_NOT_FOUND;
    }
    char *json = heap_caps_malloc_prefer(8193, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    long len = json != NULL ? pm->fs->read(pm->fs->ctx, fd, json, 8193) : -1;
    (void)pm->fs->close(pm->fs->ctx, fd);
    giii_err_t e = len < 0 || len > 8192
                       ? GIII_ERR_IO
                       : giii_hw_parse(&s->bus, json, (size_t)len, installed, NULL, out, why, n);
    heap_caps_free(json);
    return e;
}

static void hw_release(void)
{
    if (s->in_open) {
        (void)giii_input_disconnect(s->cfg.input, s->in_dev); /* held buttons go neutral */
        s->in_open = false;
    }
    for (int p = 0; p < GIII_BUS_PORTS; p++) {
        if (s->hw_leased[p]) {
            (void)giii_bus_close(&s->bus, GIII_OWNER_OS, s->hw_lease[p]);
            s->hw_leased[p] = false;
        }
    }
    for (uint8_t i = 0; i < s->hw.ndev; i++) {
        giii_devreg_remove(&s->devs, s->dev_entry[i]);
    }
    memset(&s->hw, 0, sizeof(s->hw));
    s->hw_pkg[0] = '\0';
}

static giii_err_t hw_apply(const char *pkg, const giii_hw_profile_t *hw, char *why, size_t n)
{
    hw_release();
    s->hw = *hw;
    (void)snprintf(s->hw_pkg, sizeof(s->hw_pkg), "%s", pkg);
    giii_err_t err = GIII_OK;
    /* the OS holds the GPIO ports with inputs; I2C ports stay for the drivers, powered */
    for (uint8_t p = 0; p < s->bus.nports && err == GIII_OK; p++) {
        giii_bus_req_t q = {.port = s->bus.ports[p].id, .fn = hw->use[p]};
        uint16_t ma = 0;
        for (uint8_t i = 0; i < hw->ndev; i++) {
            ma = (uint16_t)(ma + (hw->dev[i].port == p ? hw->dev[i].ma : 0));
        }
        q.power_ma = hw->power[p] ? (ma > 0 ? ma : 1) : 0;
        if (hw->use[p] == GIII_BUSFN_GPIO) {
            for (uint8_t i = 0; i < hw->nin; i++) {
                const giii_hw_input_t *in = &hw->in[i];
                if (in->port == p) {
                    q.pins |= (uint8_t)(1u << (in->pin - 1));
                    q.modes[in->pin - 1] = in->pull;
                    if (in->kind == GIII_HWIN_ENCODER) {
                        q.pins |= (uint8_t)(1u << (in->pin_b - 1));
                        q.modes[in->pin_b - 1] = in->pull;
                    }
                }
            }
        } else if (hw->use[p] == GIII_BUSFN_I2C) {
            for (uint8_t i = 0; i < hw->ndev && q.naddr < GIII_BUS_ADDRS; i++) {
                if (hw->dev[i].port == p) {
                    q.addrs[q.naddr++] = hw->dev[i].addr;
                }
            }
            q.hz = hw->hz[p];
            if (q.naddr == 0) {
                continue;
            }
        } else {
            continue;
        }
        if (q.fn == GIII_BUSFN_GPIO && q.pins == 0) {
            continue;
        }
        err = giii_bus_open(&s->bus, GIII_OWNER_OS, &q, &s->hw_lease[p], why, n);
        s->hw_leased[p] = err == GIII_OK;
    }
    if (err == GIII_OK && hw->nin > 0 && s->cfg.input != NULL) {
        giii_input_caps_t caps = {.cls = GIII_DEV_GPIO, .buttons = 0};
        (void)snprintf(caps.name, sizeof(caps.name), "ports");
        for (uint8_t i = 0; i < hw->nin; i++) {
            caps.buttons |= 1u << hw->in[i].code;
            if (hw->in[i].kind == GIII_HWIN_ENCODER) {
                caps.buttons |= 1u << hw->in[i].code_b;
            }
        }
        err = giii_input_connect(s->cfg.input, &caps, &s->in_dev);
        s->in_open = err == GIII_OK;
    }
    for (uint8_t i = 0; i < hw->ndev; i++) {
        s->dev_entry[i] = -1; /* listed once a probe finds it (next poll) */
    }
    memset(s->enc, 0, sizeof(s->enc));
    s->next_probe = 0;
    if (err != GIII_OK) {
        hw_release();
    }
    return err;
}

static void probe_devices(int64_t now)
{
    if (now < s->next_probe) {
        return;
    }
    s->next_probe = now + PROBE_US;
    for (uint8_t i = 0; i < s->hw.ndev; i++) {
        const giii_hw_device_t *d = &s->hw.dev[i];
        if (!s->hw_leased[d->port]) {
            continue;
        }
        bool here =
            giii_bus_probe(&s->bus, GIII_OWNER_OS, s->hw_lease[d->port], d->addr) == GIII_OK;
        if (here && s->dev_entry[i] < 0) {
            char f[GIII_DEVREG_FEATURE];
            (void)snprintf(f, sizeof(f), "port.%c.%.20s", s->bus.ports[d->port].id[0] + 32,
                           d->name[0] ? d->name : "device");
            for (char *c = f; *c; c++) {
                *c = (*c >= 'A' && *c <= 'Z') ? (char)(*c + 32) : (*c == '-' ? '_' : *c);
            }
            s->dev_entry[i] =
                giii_devreg_add(&s->devs, GIII_DEVSRC_PORT, d->name, f, "", GIII_OWNER_OS);
            ESP_LOGI(TAG, "Port %s 0x%02x (%s): found", s->bus.ports[d->port].id, d->addr, d->name);
        } else if (!here && s->dev_entry[i] >= 0) {
            giii_devreg_remove(&s->devs, s->dev_entry[i]); /* unplugged (I2C has no hotplug) */
            s->dev_entry[i] = -1;
            ESP_LOGW(TAG, "Port %s 0x%02x (%s): gone", s->bus.ports[d->port].id, d->addr, d->name);
        }
    }
}

static void poll_inputs(int64_t now)
{
    for (uint8_t i = 0; s->in_open && i < s->hw.nin; i++) {
        const giii_hw_input_t *in = &s->hw.in[i];
        giii_bus_handle_t h = s->hw_lease[in->port];
        bool a = false, b = false;
        if (giii_bus_gpio_read(&s->bus, GIII_OWNER_OS, h, in->pin, &a) != GIII_OK) {
            continue;
        }
        if (in->kind == GIII_HWIN_BUTTON) {
            bool down = in->active_low ? !a : a;
            if (down != s->btn_state[i] && now - s->btn_since[i] >= DEBOUNCE_US) {
                s->btn_state[i] = down;
                s->btn_since[i] = now;
                giii_input_button(s->cfg.input, s->in_dev, in->code, down, now);
            }
        } else if (giii_bus_gpio_read(&s->bus, GIII_OWNER_OS, h, in->pin_b, &b) == GIII_OK) {
            int step = giii_encoder_step(&s->enc[i], a, b);
            if (step != 0) {
                uint16_t code = step > 0 ? in->code : in->code_b;
                giii_input_button(s->cfg.input, s->in_dev, code, true, now); /* one detent */
                giii_input_button(s->cfg.input, s->in_dev, code, false, now);
            }
        }
    }
}

/* --- lifecycle
 * ------------------------------------------------------------------------------------- */

void bus_glue_start(const bus_glue_config_t *cfg)
{
    s = heap_caps_calloc_prefer(1, sizeof(*s), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s == NULL) {
        ESP_LOGE(TAG, "no memory for the bus broker: external hardware is off");
        return;
    }
    s->cfg = *cfg;
    static const giii_bus_ops_t ops = {i2c_xfer, i2c_recover, gpio_cfg, gpio_rd, gpio_wr, uart_op,
                                       uart_cl,  uart_wr,     uart_rd,  power,   now_us,  NULL};
    uint8_t n;
    const giii_bus_port_t *ports =
        giii_bus_ports_cores3_pad(cfg->hardware_test, cfg->pocket_pad, &n);
    giii_bus_init(&s->bus, &ops, ports, n, POWER_BUDGET_MA);
    giii_devreg_init(&s->devs);
    (void)giii_devreg_add(&s->devs, GIII_DEVSRC_BUILTIN, "touch", "input.touch", "", GIII_OWNER_OS);
    char id[65] = "";
    giii_save_info_t info;
    if (cfg->saves != NULL &&
        giii_save_read(cfg->saves, "hardware", id, sizeof(id) - 1, &info) == GIII_OK) {
        id[info.length < sizeof(id) - 1 ? info.length : sizeof(id) - 1] = '\0';
        char why[160] = "";
        giii_hw_profile_t *hw =
            heap_caps_malloc_prefer(sizeof(*hw), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        giii_err_t e = hw == NULL ? GIII_ERR_NO_MEM : read_hw(id, hw, why, sizeof(why));
        if (e == GIII_OK) {
            e = hw_apply(id, hw, why, sizeof(why));
        }
        ESP_LOGI(TAG, "hardware profile %s: %s %s", id, giii_err_name(e), why);
        heap_caps_free(hw);
    }
    ESP_LOGI(TAG, "bus broker: %u connectors, 5 V budget %u mA", (unsigned)n, POWER_BUDGET_MA);
}

void bus_glue_poll(int64_t now_us)
{
    if (s == NULL) {
        return;
    }
    poll_inputs(now_us);
    probe_devices(now_us);
}

giii_bus_t *bus_glue_bus(void)
{
    return s != NULL ? &s->bus : NULL;
}

giii_devreg_t *bus_glue_devices(void)
{
    return s != NULL ? &s->devs : NULL;
}

giii_feature_status_t bus_glue_feature(void *board, const char *name)
{
    giii_feature_status_t st = giii_board_feature(board, name);
    if (st != GIII_FEATURE_SUPPORTED && s != NULL && giii_devreg_has(&s->devs, name)) {
        return GIII_FEATURE_SUPPORTED; /* a device or a provider brings it */
    }
    return st;
}

void bus_glue_app_gone(giii_owner_t owner)
{
    if (s != NULL) {
        giii_bus_release_owner(&s->bus, owner);
        giii_devreg_drop_provider(&s->devs, owner);
    }
}

void bus_glue_suspend(const char *why)
{
    if (s != NULL) {
        giii_bus_all_gone(&s->bus, why);
    }
}

bool bus_glue_is_hardware(const char *pkg)
{
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    const giii_pkgrec_t *r = pm != NULL ? giii_pkgmgr_find(pm, pkg) : NULL;
    if (r == NULL || s == NULL) {
        return false;
    }
    char path[200];
    (void)snprintf(path, sizeof(path), "/packages/%s/%s/hardware.json", r->id, r->dir);
    int fd = pm->fs->open(pm->fs->ctx, path, GIII_FS_READ);
    if (fd >= 0) {
        (void)pm->fs->close(pm->fs->ctx, fd);
    }
    return fd >= 0;
}

static void row(giii_sh_plan_row_t *rows, uint8_t max, uint8_t *n, uint8_t status,
                const char *label, const char *to)
{
    if (*n < max) {
        giii_sh_plan_row_t *r = &rows[(*n)++];
        memset(r, 0, sizeof(*r));
        (void)snprintf(r->label, sizeof(r->label), "%s", label);
        (void)snprintf(r->from, sizeof(r->from), "-");
        (void)snprintf(r->to, sizeof(r->to), "%s", to);
        r->status = status;
    }
}

int bus_glue_plan(const char *pkg, giii_sh_plan_row_t *rows, uint8_t max, uint8_t *n)
{
    *n = 0;
    if (s == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    giii_hw_profile_t *hw =
        heap_caps_malloc_prefer(sizeof(*hw), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    char why[160] = "";
    giii_err_t e = hw == NULL ? GIII_ERR_NO_MEM : read_hw(pkg, hw, why, sizeof(why));
    if (e != GIII_OK) {
        /* refused before anything changes: the reason is the only row */
        row(rows, max, n, GIII_SH_PLAN_SKIPPED, "hardware.json", why);
        heap_caps_free(hw);
        ESP_LOGW(TAG, "hardware profile %s refused: %s", pkg, why);
        return GIII_OK; /* the plan shows the reason and offers nothing to enable */
    }
    static const char *const fns[] = {"-", "I2C", "GPIO", "UART"};
    for (uint8_t p = 0; p < s->bus.nports; p++) {
        if (hw->use[p] != 0) {
            char to[48];
            (void)snprintf(to, sizeof(to), "%s%s", fns[hw->use[p]], hw->power[p] ? " + 5V" : "");
            row(rows, max, n, GIII_SH_PLAN_CHANGE, s->bus.ports[p].name, to);
        }
    }
    for (uint8_t i = 0; i < hw->ndev; i++) {
        char label[48], to[48];
        (void)snprintf(label, sizeof(label), "%s 0x%02x", s->bus.ports[hw->dev[i].port].id,
                       hw->dev[i].addr);
        (void)snprintf(to, sizeof(to), "%.20s %.24s", hw->dev[i].name, hw->dev[i].driver);
        row(rows, max, n, GIII_SH_PLAN_CHANGE, label, to);
    }
    for (uint8_t i = 0; i < hw->nin; i++) {
        char label[48];
        (void)snprintf(label, sizeof(label), "%s pin %u%s", s->bus.ports[hw->in[i].port].id,
                       hw->in[i].pin, hw->in[i].kind == GIII_HWIN_ENCODER ? "+" : "");
        row(rows, max, n, GIII_SH_PLAN_CHANGE, label,
            hw->in[i].kind == GIII_HWIN_ENCODER ? "encoder" : "button");
    }
    heap_caps_free(hw);
    return GIII_OK;
}

int bus_glue_apply(const char *pkg)
{
    if (s == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    giii_hw_profile_t *hw =
        heap_caps_malloc_prefer(sizeof(*hw), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    char why[160] = "";
    giii_err_t e = hw == NULL ? GIII_ERR_NO_MEM : read_hw(pkg, hw, why, sizeof(why));
    if (e == GIII_OK) {
        e = hw_apply(pkg, hw, why, sizeof(why));
    }
    heap_caps_free(hw);
    if (e == GIII_OK && s->cfg.saves != NULL) {
        (void)giii_save_write(s->cfg.saves, "hardware", 1, pkg, (uint32_t)strlen(pkg));
    }
    ESP_LOGI(TAG, "hardware profile %s: %s %s", pkg, giii_err_name(e), why);
    return e;
}
