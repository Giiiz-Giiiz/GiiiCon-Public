#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bus_glue.h"
#include "driver/gpio.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_sleep.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "ext_glue.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "giii/audio/codecs.h"
#include "giii/audio/i2s.h"
#include "giii/audio/service.h"
#include "giii/buildinfo.h"
#include "giii/camera/camera.h"
#include "giii/camera/esp.h"
#include "giii/core/supervisor.h"
#include "giii/gfx/compositor.h"
#include "giii/gfx/font.h"
#include "giii/gfx/ili9342.h"
#include "giii/hal/board.h"
#include "giii/input/adapters.h"
#include "giii/input/input.h"
#include "giii/input/touch.h"
#include "giii/measure.h"
#include "giii/net/esp.h"
#include "giii/net/net.h"
#include "giii/net/wifi.h"
#include "giii/pkg/pkgmgr.h"
#include "giii/platform.h"
#include "giii/runtime/builtin.h"
#include "giii/sdk.h"
#include "giii/sensor/chips.h"
#include "giii/sensor/sensor.h"
#include "giii/storage/save.h"
#include "giii/storage/service.h"
#include "giii/time/clock.h"
#include "giii/time/jobs.h"
#include "giii/time/power.h"
#include "giii/time/rtc.h"
#include "giii/trust.h"
#include "lua_glue.h"
#include "native_glue.h"
#include "net_glue.h"
#include "ota_glue.h"
#include "otg_glue.h"
#include "sd_glue.h"
#include "sdkconfig.h"
#include "secret_glue.h"
#include "shell_glue.h"
#include "store_glue.h"
#include "usb_glue.h"
#include "wasm_glue.h"

#if CONFIG_SPIRAM
#include "esp_psram.h"
#endif

static const char *TAG = "giiicon";

#define MAX_APPS 8
#define TICK_MS 10
#define TOUCH_ROTATION 2 /* the display is flipped 180 (MADCTL 0xC8): touch turns with it */

/* Large OS state lives on the heap (PSRAM preferred) instead of static DRAM. */
static giii_supervisor_t *s_sup;
static giii_app_instance_t *s_apps;
static giii_builtin_runtime_t s_builtin;
static giii_storage_t s_storage;
static giii_storage_t s_sd_storage;
static giii_storage_usage_t s_sd_usage[MAX_APPS];
static giii_storage_usage_t s_usage[MAX_APPS];
static giii_fs_t s_sysfs;
static bool s_sysfs_ok;
static wl_handle_t s_wl = WL_INVALID_HANDLE;
static giii_trust_t *s_trust; /* ~7 KB: heap, not static DRAM */
static giii_i2c_bus_t s_i2c_int;
static giii_board_t s_board;
static giii_err_t s_board_err = GIII_ERR_UNAVAILABLE;
static giii_ili9342_t s_lcd;
static giii_comp_t s_comp;
static giii_err_t s_display_err = GIII_ERR_UNAVAILABLE;
static int64_t s_full_flush_us;
static giii_input_router_t *s_input;
static giii_touch_t *s_touch;
static uint8_t s_pek_dev;
static giii_err_t s_touch_err = GIII_ERR_UNAVAILABLE;
#define AUDIO_RATE 48000
static giii_clock_t s_clock;
static giii_jobs_t *s_jobs;
static giii_power_t *s_power; /* heap */
static uint32_t s_boot_id;
static giii_err_t s_rtc_err = GIII_ERR_UNAVAILABLE;
static giii_wifi_t *s_wifi;
static giii_net_t *s_net;
static giii_ble_t *s_ble;
static giii_net_app_t *s_net_app;
static giii_err_t s_net_err = GIII_ERR_UNAVAILABLE;
static giii_camera_t *s_camera;
static giii_sensors_t *s_sensors;
static giii_bmi270_t s_imu;
static giii_bmm150_t s_mag;
static bool s_imu_ok, s_mag_ok, s_als_ok;
static volatile int64_t s_sntp_epoch; /* set by the SNTP callback, applied on the OS task */
static giii_audio_t *s_audio;
static SemaphoreHandle_t s_audio_mutex;
static giii_err_t s_audio_err = GIII_ERR_UNAVAILABLE;

static void lcd_reset(void *ctx, bool level)
{
    giii_aw9523_set(ctx, 1, GIII_AW9523_P1_LCD_RST, level);
}

/* Boot screen: proves panel, compositor and built-in font end to end. */
/* The boot screen: a system layer, so it must go once the shell has drawn; otherwise it stays
 * above every app's layer and an app looks frozen on "起動中". */
static uint16_t s_boot_layer;

static void start_display(void)
{
    if (s_board_err != GIII_OK) {
        return; /* no PMIC / IO expander: the panel is unpowered or not this board */
    }
    s_display_err =
        giii_ili9342_init(&s_lcd, GIII_ILI9342_AUTO, lcd_reset, &s_board.dev[GIII_HW_IOEXP]);
    s_board.lcd = s_lcd.variant == GIII_ILI9342_E ? GIII_LCD_ILI9342E : GIII_LCD_ILI9342C;
    ESP_LOGI(TAG, "lcd %s (%s) keys %02x %02x %02x %02x",
             s_board.lcd == GIII_LCD_ILI9342E ? "ILI9342E" : "ILI9342C",
             giii_err_name(s_display_err), (unsigned)s_lcd.keys[0], (unsigned)s_lcd.keys[1],
             (unsigned)s_lcd.keys[2], (unsigned)s_lcd.keys[3]);
    if (s_display_err != GIII_OK) {
        return;
    }
    static uint16_t *band;
    band = heap_caps_malloc(320 * 16 * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint16_t *screen =
        heap_caps_malloc_prefer(320 * 240 * 2, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (band == NULL || screen == NULL ||
        giii_comp_init(&s_comp, &s_lcd.disp, band, 16) != GIII_OK) {
        s_display_err = GIII_ERR_NO_MEM;
        return;
    }
    static giii_canvas_t canvas;
    giii_canvas_init(&canvas, screen, 320, 240, 320);
    giii_fill(&canvas, giii_rgb(16, 24, 48));
    giii_text_style_t st = {.color = 0xFFFF, .wrap = true, .line_gap = 2};
    char line[160];
    const giii_build_info_t *info = giii_build_info();
    snprintf(line, sizeof(line), "GiiiCon OS  起動中\n%s\n%s / %s", info->build_id,
             giii_board_variant_name(s_board.variant),
             s_board.lcd == GIII_LCD_ILI9342E ? "ILI9342E" : "ILI9342C");
    giii_draw_text(&canvas, (giii_rect_t){10, 10, 300, 100}, &st, line, strlen(line));
    giii_comp_add(&s_comp, GIII_OWNER_OS, GIII_LAYER_SYSTEM, &canvas, 0, 0, 0, -1, &s_boot_layer);
    int64_t t0 = esp_timer_get_time();
    giii_comp_compose(&s_comp); /* first frame = full screen */
    s_full_flush_us = esp_timer_get_time() - t0;
    giii_axp2101_backlight(&s_board.dev[GIII_HW_PMIC], 160);
}
static giii_saves_t s_os_saves;
static giii_err_t s_settings_err = GIII_OK;
static const giii_builtin_app_t s_builtin_apps[] = {
    {"dev.giiicon.examples.hello", giii_app_main},
};
static const giii_app_desc_t s_hello = {
    .id = "dev.giiicon.examples.hello",
    .publisher = "giiicon-examples",
    .publisher_key = "builtin",
    .origin = GIII_ORIGIN_BUILTIN,
    .sdk_min = GIII_SDK_VERSION,
    .runtime = "native-builtin",
    .entry = "giii_app_main",
    .mem_min = 4096,
};

static void on_safe_reboot(void *ctx, giii_owner_t culprit, giii_err_t reason)
{
    (void)ctx;
    /* the native crash guard (#11) and the failed-start counter (#28) see this reset */
    ESP_LOGE(TAG, "app %u did not stop (%s): safe reboot", culprit, giii_err_name(reason));
    esp_restart();
}

static void start_hal(void)
{
    /* Internal bus: GPIO12 SDA / GPIO11 SCL (PMIC, IO expander, touch, RTC, IMU, ...). */
    giii_err_t err = giii_i2c_esp_open(&s_i2c_int, 0, 12, 11, 400000, "i2c.int");
    if (err == GIII_OK) {
        s_board_err = giii_board_probe(&s_board, &s_i2c_int);
    }
    ESP_LOGI(TAG, "board %s (%s)", giii_board_variant_name(s_board.variant),
             giii_err_name(s_board_err));
    for (int i = 0; i < GIII_HW_COUNT; i++) {
        ESP_LOGI(TAG, "  %-14s %s", giii_hw_name((giii_hw_t)i),
                 giii_dev_status_name((giii_dev_status_t)s_board.dev[i].status));
    }
}

/* The power key as the owner's physical safe-mode request (#28): works without touch. */
static bool safe_key(void)
{
    if (s_board_err != GIII_OK || s_board.dev[GIII_HW_PMIC].status != GIII_DEV_OK) {
        return false;
    }
    giii_pek_t pek = GIII_PEK_NONE;
    return giii_axp2101_pek_read(&s_board.dev[GIII_HW_PMIC], &pek) == GIII_OK &&
           pek != GIII_PEK_NONE;
}

static void start_os(void)
{
    giii_heap_stats_t heap;
    const giii_platform_t *p = giii_platform_default();
    p->heap_stats(p->ctx, &heap);
    s_trust = heap_caps_malloc_prefer(sizeof(*s_trust), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    ESP_ERROR_CHECK(s_trust != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    giii_supervisor_config_t cfg = {
        .platform = p,
        .max_apps = MAX_APPS,
        /* Apps budget from what is actually free; final policy comes with ADR-005. */
        .mem_pool_bytes = (uint32_t)(heap.internal.free_bytes / 2 + heap.psram.free_bytes),
        .mem_reserve_bytes = 64 * 1024,
        .stop_deadline_us = 2 * 1000 * 1000,
        .slow_handler_us = 50 * 1000,
        .events_per_round = 8,
        .request_safe_reboot = on_safe_reboot,
        .feature_query = bus_glue_feature, /* the board's, then devices and providers (#26) */
        .feature_ctx = &s_board,
        .permissions_for = giii_trust_permissions_for,
        .perm_ctx = s_trust,
    };
    giii_trust_init(s_trust, NULL);
    s_sup = heap_caps_malloc_prefer(sizeof(*s_sup), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    s_apps = heap_caps_malloc_prefer(sizeof(*s_apps) * MAX_APPS, 2, MALLOC_CAP_SPIRAM,
                                     MALLOC_CAP_INTERNAL);
    ESP_ERROR_CHECK(s_sup != NULL && s_apps != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(giii_sup_init(s_sup, &cfg, s_apps) == GIII_OK ? ESP_OK : ESP_FAIL);
    giii_builtin_runtime_init(&s_builtin, s_sup, s_builtin_apps,
                              sizeof(s_builtin_apps) / sizeof(s_builtin_apps[0]));
    giii_sup_add_runtime(s_sup, &s_builtin.runtime);

    /*
     * Internal flash FAT ("storage" partition) holds OS settings and recovery
     * data; the SD card (packages, user data) is mounted by the HAL (#4).
     */
    esp_vfs_fat_mount_config_t mount = {
        .format_if_mount_failed = true,
        .max_files = 8,
        .allocation_unit_size = 4096,
    };
    esp_err_t e = esp_vfs_fat_spiflash_mount_rw_wl("/sys", "storage", &mount, &s_wl);
    if (e == ESP_OK) {
        giii_fs_posix_init(&s_sysfs, "/sys");
        giii_storage_init(&s_storage, s_sup, s_usage, 0);
        s_sysfs_ok = giii_storage_mount(&s_storage, &s_sysfs, NULL) == GIII_OK;
    }
    /* Owner decisions persist on internal flash; without it they last until reboot. */
    if (s_sysfs_ok &&
        giii_saves_init(&s_os_saves, &s_sysfs, "/data/dev.giiicon.os/.saves", 3) == GIII_OK) {
        s_trust->store = &s_os_saves;
        s_settings_err = giii_trust_load(s_trust);
        if (s_settings_err != GIII_OK) {
            ESP_LOGW(TAG, "trust settings unreadable; consent will be asked again");
        }
    }
    if (!s_sysfs_ok) {
        ESP_LOGE(TAG, "internal storage unavailable (%s)", esp_err_to_name(e));
    }
}

/*
 * Input (#13): the router delivers into the receiver's supervisor queue as
 * GIII_EVT_INPUT (a = kind | phase << 8 | code << 16, b = value, or x | y << 16
 * for touch/pointer/gesture). HOME and the emergency menu go to the shell.
 */
static void input_deliver(void *ctx, giii_owner_t to, const giii_input_event_t *ev)
{
    (void)ctx;
    giii_event_t e = {
        .type = GIII_EVT_INPUT,
        .a =
            (int32_t)((uint32_t)ev->kind | ((uint32_t)ev->phase << 8) | ((uint32_t)ev->code << 16)),
        .t_us = ev->t_us,
    };
    if (ev->kind == GIII_IN_TOUCH || ev->kind == GIII_IN_POINTER || ev->kind == GIII_IN_GESTURE) {
        e.b = (int32_t)(((uint32_t)(uint16_t)ev->x) | ((uint32_t)(uint16_t)ev->y << 16));
        /* only moves coalesce, per contact (touch) or for the pointer */
        if (ev->kind != GIII_IN_GESTURE && ev->phase == GIII_PH_MOVE) {
            e.key = (uint16_t)((ev->kind << 8) | (ev->code & 0xFF));
        }
    } else {
        e.b = ev->value;
    }
    if (to == GIII_OWNER_OS) {
        shell_glue_input(ev); /* no app in front: the shell (#22) holds the focus */
        return;
    }
    giii_sup_post(s_sup, to, &e);
}

static void input_reserved(void *ctx, giii_reserved_t what)
{
    (void)ctx;
    /* Both bring the shell (#22) back: the emergency menu is its quick panel and settings. */
    ESP_LOGI(TAG, "reserved %s", what == GIII_RESERVED_HOME ? "HOME" : "emergency menu");
    if (what == GIII_RESERVED_HOME && usb_glue_modal()) {
        usb_glue_home(); /* HOME declines the open prompt, as the power key does */
        return;
    }
    giii_sup_home(s_sup);
    shell_glue_home();
}

/* Mode, gesture/INT mode, power mode, threshold, firmware: what the controller is doing. */
static void touch_regs(const char *when)
{
    giii_i2c_dev_t *td = &s_board.dev[GIII_HW_TOUCH];
    uint8_t mode = 0xEE, g_mode = 0xEE, power = 0xEE, thresh = 0xEE, fw = 0xEE;
    (void)giii_i2c_read(td, 0x00, &mode, 1);
    (void)giii_i2c_read(td, 0xA4, &g_mode, 1);
    (void)giii_i2c_read(td, 0xA5, &power, 1);
    (void)giii_i2c_read(td, 0x80, &thresh, 1);
    (void)giii_i2c_read(td, 0xA6, &fw, 1);
    ESP_LOGD(TAG, "touch %s: mode %02x int %02x power %02x threshold %02x firmware %02x", when,
             mode, g_mode, power, thresh, fw);
}

/* The touch controller (FT6336) keeps its power across an ESP reset, so a wedged one stays
 * wedged after a reboot: it can answer on I2C and still report no contact. Its reset line is
 * AW9523 P0_0: pulse it, give the chip time to boot, then set it up again. The I2C layer stops
 * talking to a device after three failures in a row; this re-arms it. */
static giii_err_t touch_reset(void)
{
    giii_i2c_dev_t *td = &s_board.dev[GIII_HW_TOUCH];
    (void)giii_aw9523_set(&s_board.dev[GIII_HW_IOEXP], 0, 0x01, false);
    vTaskDelay(pdMS_TO_TICKS(5));
    (void)giii_aw9523_set(&s_board.dev[GIII_HW_IOEXP], 0, 0x01, true);
    vTaskDelay(pdMS_TO_TICKS(300)); /* FT6336: about 300 ms from reset to I2C */
    giii_i2c_dev_reset(td);
    if (td->status != GIII_DEV_OK)
        td->status = GIII_DEV_OK; /* absent / wrong id after a hang: probe again */
    return giii_ft6336_init(td);
}

static giii_err_t touch_recover(void)
{
    giii_i2c_dev_t *td = &s_board.dev[GIII_HW_TOUCH];
    ESP_LOGW(TAG, "touch: controller not answering (%s, %u errors in %u transfers): resetting it",
             giii_dev_status_name(td->status), (unsigned)td->errors, (unsigned)td->transfers);
    giii_err_t err = touch_reset();
    ESP_LOGW(TAG, "touch: reset %s", giii_err_name(err));
    return err;
}

static void start_pad(void);

static void start_input(void)
{
    s_input = heap_caps_malloc_prefer(sizeof(*s_input), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    s_touch = heap_caps_malloc_prefer(sizeof(*s_touch), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    ESP_ERROR_CHECK(s_input != NULL && s_touch != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    giii_input_config_t cfg = {
        .platform = giii_platform_default(),
        .deliver = input_deliver,
        .reserved = input_reserved,
    };
    giii_input_init(s_input, &cfg);
    if (s_board.dev[GIII_HW_PMIC].status == GIII_DEV_OK) {
        giii_input_caps_t caps = {.cls = GIII_DEV_POWER_KEY, .name = "power key"};
        giii_input_connect(s_input, &caps, &s_pek_dev);
    }
    if (s_board.dev[GIII_HW_IOEXP].status == GIII_DEV_OK) {
        /* always from a clean state: a reboot alone does not reset the controller */
        touch_regs("before reset");
        giii_err_t terr = touch_reset();
        if (terr != GIII_OK)
            ESP_LOGW(TAG, "touch: reset at boot %s", giii_err_name(terr));
        touch_regs("after reset");
    }
    if (s_board.dev[GIII_HW_TOUCH].status == GIII_DEV_OK) {
        giii_touch_config_t tc;
        giii_touch_default_config(&tc);
        tc.rotation = TOUCH_ROTATION;
        s_touch_err = giii_touch_init(s_touch, s_input, &tc);
    }
    ESP_LOGI(TAG, "input: touch %s, power key %s", giii_err_name(s_touch_err),
             s_pek_dev != 0 ? "yes" : "no");
    start_pad();
}

/* --- Pocket pad (M-Bus buttons) ----------------------------------------------------------------
 */

#if CONFIG_GIII_POCKET_PAD
#define POCKET_PAD_ON true
#else
#define POCKET_PAD_ON false
#endif

static giii_gpio_input_t *s_pad;
static uint64_t s_pad_pins;    /* GPIOs read for the pad */
static uint32_t s_pad_swallow; /* pressed to wake the unit: not delivered until let go */

static void start_pad(void)
{
#if CONFIG_GIII_POCKET_PAD
    /* The pad's buttons short their pin to GND (Pocket hardware/make_pcb.py, checked on a unit). */
    static const struct {
        uint8_t gpio;
        uint16_t code;
    } k_pad[] = {
        {6, GIII_BTN_UP}, {10, GIII_BTN_DOWN}, {18, GIII_BTN_LEFT}, {8, GIII_BTN_RIGHT},
        {7, GIII_BTN_A},  {17, GIII_BTN_B},    {9, GIII_BTN_START}, {5, GIII_BTN_SELECT},
    };
    giii_gpio_map_t map[sizeof(k_pad) / sizeof(k_pad[0])];
    uint8_t n = 0;
    uint64_t pins = 0;
    for (size_t i = 0; i < sizeof(k_pad) / sizeof(k_pad[0]); i++) {
#if CONFIG_GIII_MEASURE_GPIO_MARKER
        if (k_pad[i].gpio == CONFIG_GIII_MEASURE_GPIO_MARKER_PIN) {
            ESP_LOGW(TAG, "pad: GPIO%u is the measurement marker in this build: button off",
                     k_pad[i].gpio);
            continue;
        }
#endif
        map[n++] = (giii_gpio_map_t){.bit = k_pad[i].gpio, .code = k_pad[i].code};
        pins |= 1ULL << k_pad[i].gpio;
    }
    gpio_config_t io = {.pin_bit_mask = pins,
                        .mode = GPIO_MODE_INPUT,
                        .pull_up_en = GPIO_PULLUP_ENABLE,
                        .pull_down_en = GPIO_PULLDOWN_DISABLE,
                        .intr_type = GPIO_INTR_DISABLE};
    giii_gpio_input_t *pad =
        heap_caps_calloc_prefer(1, sizeof(*pad), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    giii_err_t err = pad == NULL ? GIII_ERR_NO_MEM
                     : gpio_config(&io) != ESP_OK
                         ? GIII_ERR_IO
                         : giii_gpio_input_init(pad, s_input, "Pocket pad", map, n, 20);
    if (err != GIII_OK) {
        heap_caps_free(pad);
        ESP_LOGW(TAG, "pad: off (%s)", giii_err_name(err));
        return;
    }
    /* OPTION held 1 s: HOME. Without OPTION (marker build) the pad still works. */
    giii_err_t herr = giii_gpio_input_hold_home(pad, GIII_BTN_SELECT, 1000);
    for (int gpio = 0; gpio < 32; gpio++) {
        if (pins & (1ULL << gpio)) {
            /* keep the pull-ups in light sleep so a press can wake the unit */
            (void)gpio_sleep_set_direction(gpio, GPIO_MODE_INPUT);
            (void)gpio_sleep_set_pull_mode(gpio, GPIO_PULLUP_ONLY);
        }
    }
    s_pad = pad;
    s_pad_pins = pins;
    ESP_LOGI(TAG, "pad: %u buttons, hold OPTION for HOME: %s", (unsigned)n, giii_err_name(herr));
#endif
}

/* Bit set = pressed: a pin pulled to GND. */
static uint32_t pad_read(void)
{
    uint32_t pressed = 0;
    for (int gpio = 0; gpio < 32; gpio++) {
        if ((s_pad_pins & (1ULL << gpio)) && gpio_get_level(gpio) == 0) {
            pressed |= 1u << gpio;
        }
    }
    return pressed;
}

static void poll_pad(int64_t now_us)
{
    if (s_pad != NULL) {
        uint32_t pressed = pad_read();
        s_pad_swallow &= pressed; /* a let-go button counts again from its next press */
        giii_gpio_input_sample(s_pad, pressed & ~s_pad_swallow, now_us);
    }
}

#if CONFIG_GIII_POWER_ACTIONS
/* Light sleep: any pad button that is up now wakes the unit when pressed. */
static bool pad_sleep_arm(void)
{
    if (s_pad == NULL) {
        return false;
    }
    uint32_t down = pad_read();
    bool any = false;
    for (int gpio = 0; gpio < 32; gpio++) {
        if ((s_pad_pins & (1ULL << gpio)) && !(down & (1u << gpio))) {
            any = gpio_wakeup_enable(gpio, GPIO_INTR_LOW_LEVEL) == ESP_OK || any;
        }
    }
    return any && esp_sleep_enable_gpio_wakeup() == ESP_OK;
}

static void pad_sleep_disarm(void)
{
    for (int gpio = 0; gpio < 32; gpio++) {
        if (s_pad_pins & (1ULL << gpio)) {
            (void)gpio_wakeup_disable(gpio);
        }
    }
    (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
}
#endif

static void poll_input(void)
{
    int64_t now = esp_timer_get_time();
    giii_sup_diag_t d;
    giii_sup_diag(s_sup, &d);
    giii_owner_t focus = d.foreground != GIII_OWNER_NONE ? d.foreground : GIII_OWNER_OS;
    if (focus != s_input->focus) {
        giii_app_instance_t *a =
            d.foreground != GIII_OWNER_NONE ? giii_sup_app(s_sup, d.foreground) : NULL;
        giii_input_set_focus(s_input, focus, a != NULL && a->desc != NULL ? a->desc->id : "");
        giii_audio_set_foreground(s_audio, d.foreground);
        if (s_camera != NULL) {
            giii_camera_set_foreground(s_camera, d.foreground);
        }
    }
    poll_pad(now);
    static int64_t touch_check;
    if (s_touch_err == GIII_OK && s_board.dev[GIII_HW_TOUCH].status == GIII_DEV_OK &&
        now >= touch_check) {
        touch_check = now + 2000 * 1000;
        if (giii_ft6336_asleep(&s_board.dev[GIII_HW_TOUCH])) {
            touch_regs("left active mode");
            (void)giii_ft6336_init(&s_board.dev[GIII_HW_TOUCH]);
        }
    }
    /* A reset blocks this task for ~300 ms: back off (1 s, 2 s, ... 64 s) while it stays dead. */
    static int64_t touch_retry;
    static uint8_t touch_fails;
    if (s_touch_err == GIII_OK && s_board.dev[GIII_HW_TOUCH].status != GIII_DEV_OK &&
        now >= touch_retry) {
        bool ok = touch_recover() == GIII_OK && s_board.dev[GIII_HW_TOUCH].status == GIII_DEV_OK;
        touch_fails = ok ? 0 : (uint8_t)(touch_fails < 6 ? touch_fails + 1 : 6);
        touch_retry = now + ((int64_t)1000 * 1000 << touch_fails);
    }
    if (s_touch_err == GIII_OK) {
        giii_touch_point_t pts[GIII_TOUCH_MAX_POINTS];
        int n = giii_ft6336_read(&s_board.dev[GIII_HW_TOUCH], pts, GIII_TOUCH_MAX_POINTS);
        /* A system prompt (USB, #20) owns the screen: apps see the touch end, never the tap. */
        /* Answers on release, and only for a press that began on the prompt. */
        static bool s_finger_down, s_press_on_modal;
        static int s_press_x, s_press_y, s_last_x, s_last_y;
        static int64_t s_press_at;
        bool modal = usb_glue_modal();
        if (n > 0) {
            /* the prompt is drawn on the flipped screen: turn the raw point the same way */
            int16_t tx = (int16_t)pts[0].x, ty = (int16_t)pts[0].y;
            giii_touch_rotate(TOUCH_ROTATION, 320, 240, &tx, &ty);
            if (!s_finger_down) {
                s_press_on_modal = modal;
                s_press_at = now;
                s_press_x = tx;
                s_press_y = ty;
            }
            s_last_x = tx;
            s_last_y = ty;
        } else if (s_finger_down && s_press_on_modal && modal) {
            usb_glue_tap(s_press_x, s_press_y, s_last_x, s_last_y, s_press_at);
        }
        s_finger_down = n > 0;
        if (modal) {
            n = 0;
        }
        giii_touch_sample_t smp[GIII_TOUCH_MAX_POINTS];
        for (int i = 0; i < n; i++) {
            smp[i] = (giii_touch_sample_t){pts[i].x, pts[i].y, pts[i].id};
        }
        giii_touch_frame(s_touch, smp, n, now);
        giii_touch_tick(s_touch, now);
    }
    static int64_t next_pek;
    if (s_pek_dev != 0 && now >= next_pek) {
        next_pek = now + 50 * 1000;
        giii_pek_t pek = GIII_PEK_NONE;
        if (giii_axp2101_pek_read(&s_board.dev[GIII_HW_PMIC], &pek) == GIII_OK &&
            pek != GIII_PEK_NONE) {
            if (usb_glue_modal() && pek == GIII_PEK_SHORT) {
                usb_glue_home(); /* HOME declines the open prompt */
            } else {
                giii_input_reserved(s_input, pek == GIII_PEK_SHORT ? GIII_RESERVED_HOME
                                                                   : GIII_RESERVED_EMERGENCY);
            }
        }
    }
    giii_input_tick(s_input, now);
}

#if CONFIG_GIII_MEASURE_ENABLE
static int s_selftest_home;
static int s_selftest_wrong;

static void selftest_deliver(void *ctx, giii_owner_t to, const giii_input_event_t *ev)
{
    (void)ctx;
    if (ev->code == GIII_BTN_HOME || (to == 2 && ev->kind == GIII_IN_BUTTON)) {
        s_selftest_wrong++; /* HOME leaked, or a pre-switch press reached the new app */
    }
}

static void selftest_reserved(void *ctx, giii_reserved_t what)
{
    (void)ctx;
    s_selftest_home += what == GIII_RESERVED_HOME;
}

/* Reserved HOME and focus neutral on a private router (does not touch the live one). */
static bool input_selftest(void)
{
    giii_input_router_t *r =
        heap_caps_malloc_prefer(sizeof(*r), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (r == NULL) {
        return false;
    }
    giii_input_config_t cfg = {.platform = giii_platform_default(),
                               .deliver = selftest_deliver,
                               .reserved = selftest_reserved};
    giii_input_init(r, &cfg);
    giii_input_caps_t caps = {.cls = GIII_DEV_GPIO, .name = "selftest"};
    uint8_t dev = 0;
    giii_input_connect(r, &caps, &dev);
    giii_input_set_focus(r, 1, "a");
    giii_input_button(r, dev, GIII_BTN_A, true, 0);
    giii_input_set_focus(r, 2, "b");
    giii_input_button(r, dev, GIII_BTN_A, false, 1);
    giii_input_button(r, dev, GIII_BTN_HOME, true, 2);
    giii_input_button(r, dev, GIII_BTN_HOME, false, 3);
    bool ok = s_selftest_home == 1 && s_selftest_wrong == 0 && r->stats.neutral_releases == 1;
    heap_caps_free(r);
    return ok;
}
#endif

/*
 * Audio (#14): one service owns AW88298 + ES7210 on the shared I2S1 bus. The
 * amplifier is powered only while something plays (ramped, then cut after
 * 2 s of silence); the ADC only while something records.
 */
static void audio_lock(void *ctx)
{
    (void)ctx;
    xSemaphoreTake(s_audio_mutex, portMAX_DELAY);
}

static void audio_unlock(void *ctx)
{
    (void)ctx;
    xSemaphoreGive(s_audio_mutex);
}

static giii_err_t audio_output_power(void *ctx, bool on)
{
    (void)ctx;
    giii_i2c_dev_t *ioexp = &s_board.dev[GIII_HW_IOEXP];
    giii_err_t err = on ? giii_aw9523_set(ioexp, 0, GIII_AW9523_P0_SPK_EN, true) : GIII_OK;
    if (err == GIII_OK) {
        err = giii_aw88298_enable(&s_board.dev[GIII_HW_AMP], AUDIO_RATE, on);
    }
    if (!on) {
        (void)giii_aw9523_set(ioexp, 0, GIII_AW9523_P0_SPK_EN, false);
    }
    return err;
}

static giii_err_t audio_input_power(void *ctx, bool on)
{
    (void)ctx;
    return on ? giii_es7210_init(&s_board.dev[GIII_HW_ADC])
              : giii_es7210_power_down(&s_board.dev[GIII_HW_ADC]);
}

static void audio_mic_indicator(void *ctx, bool in_use)
{
    (void)ctx;
    /* The status bar indicator is drawn by the shell (#22); the log is the record for now. */
    ESP_LOGI(TAG, "microphone %s", in_use ? "IN USE" : "idle");
}

static void start_audio(void)
{
    bool amp = s_board.dev[GIII_HW_AMP].status == GIII_DEV_OK;
    bool adc = s_board.dev[GIII_HW_ADC].status == GIII_DEV_OK;
    s_audio = heap_caps_malloc(sizeof(*s_audio), MALLOC_CAP_INTERNAL); /* real-time data */
    s_audio_mutex = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(s_audio != NULL && s_audio_mutex != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    giii_audio_config_t cfg = {
        .rate = AUDIO_RATE,
        .out_channels = 1,
        .volume_limit_q15 = 26000, /* about -2 dBFS until the speaker limit is measured */
        .output_power = audio_output_power,
        .input_power = audio_input_power,
        .mic_indicator = audio_mic_indicator,
        .lock = audio_lock,
        .unlock = audio_unlock,
    };
    giii_audio_init(s_audio, &cfg);
    giii_audio_attach(s_audio, s_sup);
    if (!amp && !adc) {
        ESP_LOGW(TAG, "audio: no AW88298 / ES7210 on the bus; service runs without output");
        return;
    }
    const giii_i2s_pins_t pins = {.mclk = 0, .bclk = 34, .ws = 33, .dout = 13, .din = 14};
    s_audio_err = giii_audio_i2s_start(s_audio, &pins, 1, configMAX_PRIORITIES - 2);
    ESP_LOGI(TAG, "audio: amp %s, adc %s, i2s %s", amp ? "yes" : "no", adc ? "yes" : "no",
             giii_err_name(s_audio_err));
}

#if CONFIG_GIII_MEASURE_ENABLE
/* Render cost of 8 voices for one 256-frame block on a private mixer (never the live one). */
static bool audio_selftest(double *render_us)
{
    giii_mixer_t *m = heap_caps_malloc(sizeof(*m), MALLOC_CAP_INTERNAL);
    int16_t *out = heap_caps_malloc(256 * sizeof(int16_t), MALLOC_CAP_INTERNAL);
    bool ok = m != NULL && out != NULL && giii_mix_init(m, AUDIO_RATE, 1, 16, 40) == GIII_OK;
    if (ok) {
        const giii_adsr_t env = {0, 0, 0, 20000};
        for (int i = 0; i < 8; i++) {
            giii_voice_id_t v;
            ok = ok && giii_mix_synth(m, 1, 0, (uint8_t)(1 + i % 4), 220000u * (uint32_t)(i + 1),
                                      &env, &v) == GIII_OK;
        }
        giii_mix_output(m, true, 0);
        int64_t t0 = esp_timer_get_time();
        giii_mix_render(m, out, 256);
        *render_us = (double)(esp_timer_get_time() - t0);
        int32_t peak = 0;
        for (int i = 0; i < 256; i++) {
            peak = out[i] > peak ? out[i] : peak;
        }
        /* must finish well inside the 5.3 ms a block lasts at 48 kHz */
        ok = ok && peak > 1000 && *render_us < 256.0 * 1e6 / AUDIO_RATE / 2;
    }
    heap_caps_free(m);
    heap_caps_free(out);
    return ok;
}
#endif

/*
 * Time and power (#18). The RTC keeps UTC; an RTC that lost power leaves the
 * clock "unknown". Jobs are delivered as GIII_EVT_JOB to their app. Dimming
 * and screen-off always happen; sleep and the critical-battery shutdown only
 * with CONFIG_GIII_POWER_ACTIONS (wake sources are not verified on hardware).
 */
static void post_all(const giii_event_t *e)
{
    for (giii_owner_t id = 1; id <= MAX_APPS; id++) {
        giii_app_instance_t *a = giii_sup_app(s_sup, id);
        if (a != NULL && (a->state == GIII_APP_FOREGROUND || a->state == GIII_APP_BACKGROUND)) {
            giii_sup_post(s_sup, id, e);
        }
    }
}

static void on_time_change(void *ctx, const giii_time_change_t *ch)
{
    (void)ctx;
    int64_t d = ch->delta_s;
    giii_event_t e = {.type = GIII_EVT_TIME_CHANGED,
                      .a = (int32_t)(d > INT32_MAX ? INT32_MAX : (d < INT32_MIN ? INT32_MIN : d)),
                      .b = ch->new_source,
                      .t_us = esp_timer_get_time()};
    ESP_LOGI(TAG, "wall clock changed by %lld s (source %u -> %u)", (long long)d, ch->old_source,
             ch->new_source);
    post_all(&e);
    if (s_jobs != NULL) {
        giii_jobs_time_changed(s_jobs, ch);
    }
    if (ch->new_source >= GIII_TIME_USER && s_board.dev[GIII_HW_RTC].status == GIII_DEV_OK) {
        (void)giii_rtc_store(&s_clock, &s_board.dev[GIII_HW_RTC]);
    }
}

static giii_err_t run_job(void *ctx, const giii_job_t *job, const giii_job_run_t *info)
{
    (void)ctx;
    if (job->owner == GIII_OWNER_NONE) {
        /* launching an app for its job needs the library (#22); until then the run is recorded */
        ESP_LOGI(TAG, "job %s/%s due while the app is not running", job->app, job->spec.name);
        return GIII_ERR_UNAVAILABLE;
    }
    giii_event_t e = {.type = GIII_EVT_JOB,
                      .a = job->id,
                      .b = (int32_t)(info->missed > INT32_MAX ? INT32_MAX : info->missed),
                      .t_us = esp_timer_get_time()};
    return giii_sup_post(s_sup, job->owner, &e);
}

static uint8_t wake_reason(void)
{
    switch (esp_sleep_get_wakeup_cause()) {
    case ESP_SLEEP_WAKEUP_TIMER:
        return GIII_WAKE_REASON_TIMER;
    case ESP_SLEEP_WAKEUP_EXT0:
    case ESP_SLEEP_WAKEUP_EXT1:
    case ESP_SLEEP_WAKEUP_GPIO:
        return GIII_WAKE_REASON_INPUT;
    case ESP_SLEEP_WAKEUP_UNDEFINED:
        return GIII_WAKE_REASON_BOOT;
    default:
        return GIII_WAKE_REASON_OTHER;
    }
}

static void start_time(void)
{
    s_boot_id = esp_random();
    giii_clock_init(&s_clock, giii_platform_default());
    if (s_board.dev[GIII_HW_RTC].status == GIII_DEV_OK) {
        s_rtc_err = giii_rtc_load(&s_clock, &s_board.dev[GIII_HW_RTC]);
    }
    giii_clock_listen(&s_clock, on_time_change, NULL);
    s_jobs = heap_caps_malloc_prefer(sizeof(*s_jobs), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    ESP_ERROR_CHECK(s_jobs != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    giii_jobs_init(s_jobs, &s_clock, run_job, NULL, 4);
    uint8_t *buf = s_sysfs_ok ? malloc(2048) : NULL;
    if (buf != NULL) {
        giii_save_info_t info;
        if (giii_save_read(&s_os_saves, "jobs", buf, 2048, &info) == GIII_OK &&
            giii_jobs_load(s_jobs, buf, info.length) != GIII_OK) {
            ESP_LOGW(TAG, "saved jobs are corrupt; starting without them");
        }
        free(buf);
    }
    s_power = heap_caps_malloc_prefer(sizeof(*s_power), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    ESP_ERROR_CHECK(s_power != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    giii_power_init(s_power, esp_timer_get_time());
    giii_wall_t w = giii_clock_wall(&s_clock);
    giii_power_woke(s_power, wake_reason(), esp_timer_get_time(), w.epoch_s);
    giii_jobs_event(s_jobs, GIII_JOBEV_BOOT, 0);
    ESP_LOGI(TAG, "time: rtc %s, wall %lld (source %u), wake %s", giii_err_name(s_rtc_err),
             (long long)w.epoch_s, w.source, giii_wake_reason_name(s_power->wakes[0].reason));
}

static void apply_power(uint32_t act)
{
    giii_i2c_dev_t *pmic = &s_board.dev[GIII_HW_PMIC];
    bool pmic_ok = pmic->status == GIII_DEV_OK;
    if ((act & GIII_PWR_ACT_SCREEN_ON) && pmic_ok) {
        giii_axp2101_backlight(pmic, 160);
        giii_audio_screen(s_audio, false);
    }
    if ((act & GIII_PWR_ACT_DIM) && pmic_ok) {
        giii_axp2101_backlight(pmic, s_power->policy.dim_level);
    }
    if (act & GIII_PWR_ACT_SCREEN_OFF) {
        if (pmic_ok) {
            giii_axp2101_backlight(pmic, 0);
        }
        giii_audio_screen(s_audio, true);
    }
    if (act & (GIII_PWR_ACT_SAVE_NOW | GIII_PWR_ACT_WARN_LOW | GIII_PWR_ACT_VBUS_LOST |
               GIII_PWR_ACT_SHUTDOWN)) {
        giii_event_t e = {.type = GIII_EVT_POWER, .a = (int32_t)act, .t_us = esp_timer_get_time()};
        post_all(&e);
        ESP_LOGW(TAG, "power: actions 0x%04x (battery %u mV, %d %%)", (unsigned)act,
                 s_power->battery.mv, s_power->battery.percent);
    }
    if (act & (GIII_PWR_ACT_VBUS_ON | GIII_PWR_ACT_VBUS_LOST)) {
        giii_jobs_event(
            s_jobs, (act & GIII_PWR_ACT_VBUS_ON) ? GIII_JOBEV_CHARGER_ON : GIII_JOBEV_CHARGER_OFF,
            0);
    }
    char usb_why[96];
    if ((act & (GIII_PWR_ACT_LIGHT_SLEEP | GIII_PWR_ACT_DEEP_SLEEP)) &&
        !otg_glue_sleep_ok(usb_why, sizeof(usb_why))) {
        /* a USB transfer or mode switch is running (#21): sleep waits for the next round */
        ESP_LOGI(TAG, "power: no sleep yet: %s", usb_why);
        act &= ~(uint32_t)(GIII_PWR_ACT_LIGHT_SLEEP | GIII_PWR_ACT_DEEP_SLEEP);
    }
    if (act & (GIII_PWR_ACT_LIGHT_SLEEP | GIII_PWR_ACT_DEEP_SLEEP | GIII_PWR_ACT_SHUTDOWN)) {
        bus_glue_suspend("the device went to sleep"); /* leases end, the 5 V goes off */
    }
#if CONFIG_GIII_POWER_ACTIONS
    if (act & GIII_PWR_ACT_SHUTDOWN) {
        if (pmic_ok) {
            giii_axp2101_power_off(pmic);
        }
    } else if (act & GIII_PWR_ACT_DEEP_SLEEP) {
        giii_wake_plan_t plan;
        giii_jobs_wake_plan(s_jobs, NULL, &plan);
        if (s_board.dev[GIII_HW_RTC].status == GIII_DEV_OK) {
            giii_rtc_arm(&s_board.dev[GIII_HW_RTC], &plan);
        }
        uint8_t *buf = s_sysfs_ok ? malloc(2048) : NULL;
        if (buf != NULL) {
            size_t n = giii_jobs_save(s_jobs, buf, 2048);
            if (n > 0) {
                giii_save_write(&s_os_saves, "jobs", 1, buf, (uint32_t)n);
            }
            free(buf);
        }
        if (plan.any) {
            int64_t wait = plan.epoch_s - giii_clock_wall(&s_clock).epoch_s;
            esp_sleep_enable_timer_wakeup((uint64_t)(wait > 1 ? wait : 1) * 1000000ULL);
        }
        esp_deep_sleep_start();
    } else if (act & GIII_PWR_ACT_LIGHT_SLEEP) {
        esp_sleep_enable_timer_wakeup(200 * 1000); /* poll touch / keys every 200 ms */
        bool pad_armed = pad_sleep_arm();
        esp_light_sleep_start();
        bool by_pad = pad_armed && esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO;
        if (pad_armed) {
            pad_sleep_disarm();
        }
        if (by_pad) {
            s_pad_swallow = pad_read(); /* the waking press only turns the screen on */
        }
        giii_power_woke(s_power, by_pad ? GIII_WAKE_REASON_INPUT : GIII_WAKE_REASON_TIMER,
                        esp_timer_get_time(), giii_clock_wall(&s_clock).epoch_s);
    }
#else
    static bool logged;
    if ((act & (GIII_PWR_ACT_LIGHT_SLEEP | GIII_PWR_ACT_DEEP_SLEEP | GIII_PWR_ACT_SHUTDOWN)) &&
        !logged) {
        logged = true;
        ESP_LOGI(TAG, "power: would sleep / shut down (0x%04x); CONFIG_GIII_POWER_ACTIONS is off",
                 (unsigned)act);
    }
#endif
}

static void poll_power(void)
{
    static uint32_t last_delivered;
    static uint32_t last_reserved;
    static int64_t next_battery;
    static int64_t next_jobs;
    int64_t now = esp_timer_get_time();
    uint32_t delivered = s_input->stats.delivered;
    uint32_t reserved = s_input->stats.reserved_home + s_input->stats.reserved_emergency;
    uint32_t act = 0;
    if (delivered != last_delivered || reserved != last_reserved) {
        last_delivered = delivered;
        last_reserved = reserved;
        act |= giii_power_activity(s_power, now);
    }
    giii_battery_t bat = {0};
    giii_battery_t *bp = NULL;
    if (now >= next_battery && s_board.dev[GIII_HW_PMIC].status == GIII_DEV_OK) {
        next_battery = now + 5 * 1000 * 1000;
        giii_power_status_t ps;
        if (giii_axp2101_status(&s_board.dev[GIII_HW_PMIC], &ps) == GIII_OK) {
            bat = (giii_battery_t){.mv = ps.vbat_mv,
                                   .percent = ps.percent,
                                   .calibrated = false,
                                   .charging = ps.charge == 1,
                                   .vbus = ps.vbus_good,
                                   .present = ps.battery_present};
            bp = &bat;
        }
    }
    act |= giii_power_tick(s_power, now, bp);
    if (act != 0) {
        apply_power(act);
    }
    if (now >= next_jobs) {
        next_jobs = now + 1000 * 1000;
        uint8_t cond = (s_power->battery.vbus ? GIII_JOB_NEEDS_CHARGING : 0) |
                       (s_power->state >= GIII_PWR_SCREEN_OFF ? GIII_JOB_NEEDS_IDLE : 0);
        giii_jobs_tick(s_jobs, cond);
    }
}

/*
 * Network (#17): Wi-Fi station + lwIP sockets for apps, SNTP into the clock.
 * The radio only starts when a network is saved; offline is a normal state.
 * NimBLE events and app mailboxes are polled from this same OS task.
 */
static void sock_event(void *ctx, giii_owner_t owner, uint16_t sock, uint8_t ev, giii_err_t err)
{
    (void)ctx;
    if (s_net_app != NULL) {
        giii_net_app_socket_event(s_net_app, owner, sock, ev, err);
    }
}

static void ble_event(void *ctx, giii_owner_t owner, const giii_ble_event_t *ev)
{
    (void)ctx;
    if (s_net_app != NULL) {
        giii_net_app_ble_event(s_net_app, owner, ev);
    }
}

giii_net_app_t *net_app_facade(void)
{
    return s_net_app;
}

static void on_sntp(struct timeval *tv)
{
    s_sntp_epoch = tv->tv_sec;
}

static void wifi_state(void *ctx, uint8_t state, uint8_t reason)
{
    (void)ctx;
    static bool sntp_started;
    ESP_LOGI(TAG, "wifi: %s (%s)", giii_wifi_state_name(state), giii_wifi_explain(reason));
    if (state == GIII_WIFI_ONLINE && !sntp_started) {
        sntp_started = true;
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        sntp_set_time_sync_notification_cb(on_sntp);
        esp_sntp_init();
    }
    if (state != GIII_WIFI_ONLINE && state != GIII_WIFI_LIMITED && s_net != NULL) {
        giii_net_link_down(s_net);
    }
}

static void start_net(void)
{
    s_wifi = heap_caps_malloc_prefer(sizeof(*s_wifi), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    s_net = heap_caps_malloc_prefer(sizeof(*s_net), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    ESP_ERROR_CHECK(s_wifi != NULL && s_net != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    giii_wifi_backend_t wbe;
    s_net_err = giii_wifi_esp_backend(&wbe);
    giii_wifi_init(s_wifi, s_net_err == GIII_OK ? &wbe : NULL);
    s_wifi->on_state = wifi_state;
    giii_err_t saved = secret_glue_wifi_load(s_wifi);
    if (saved != GIII_OK && saved != GIII_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "saved Wi-Fi credentials unavailable; re-enter them on device");
    }
    /* Upgrade old OS saves only after the encrypted commit succeeds. */
    if (s_sysfs_ok && saved == GIII_ERR_NOT_FOUND) {
        uint8_t legacy[1024];
        giii_save_info_t legacy_info;
        if (giii_save_read(&s_os_saves, "wifi", legacy, sizeof(legacy), &legacy_info) == GIII_OK &&
            giii_wifi_load(s_wifi, legacy, legacy_info.length) == GIII_OK &&
            secret_glue_wifi_save(s_wifi) == GIII_OK) {
            (void)giii_save_delete(&s_os_saves, "wifi");
        }
        volatile uint8_t *wipe = legacy;
        for (size_t i = 0; i < sizeof(legacy); i++) {
            wipe[i] = 0;
        }
    } else if (s_sysfs_ok && saved == GIII_OK) {
        (void)giii_save_delete(&s_os_saves, "wifi");
    }
    giii_net_config_t nc = {.sup = s_sup, .wifi = s_wifi, .deliver = sock_event};
    if (giii_sock_tls_esp_backend(&nc.backend) == GIII_OK && giii_net_init(s_net, &nc) == GIII_OK) {
        giii_net_attach(s_net);
    } else {
        heap_caps_free(s_net);
        s_net = NULL;
    }
    s_ble = heap_caps_malloc_prefer(sizeof(*s_ble), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    giii_ble_config_t bc = {.sup = s_sup, .deliver = ble_event};
    /* No pairing UI yet: broker rejects new pairing instead of accepting silently. */
    if (s_ble == NULL || giii_ble_esp_backend(&bc.backend, &bc.caps) != GIII_OK ||
        giii_ble_init(s_ble, &bc) != GIII_OK || giii_ble_attach(s_ble) != GIII_OK) {
        heap_caps_free(s_ble);
        s_ble = NULL;
        ESP_LOGW(TAG, "BLE unavailable");
    }
    s_net_app =
        heap_caps_malloc_prefer(sizeof(*s_net_app), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s_net_app != NULL) {
        giii_net_app_init(s_net_app, s_net, s_ble);
        if (giii_net_app_attach(s_net_app, s_sup) != GIII_OK) {
            heap_caps_free(s_net_app);
            s_net_app = NULL;
        }
    }
    giii_wifi_network_info_t info[1];
    if (s_net_err == GIII_OK && giii_wifi_list(s_wifi, info, 1) > 0) {
        giii_wifi_enable(s_wifi, true, esp_timer_get_time());
    }
    ESP_LOGI(TAG, "net: wifi backend %s, %s", giii_err_name(s_net_err),
             giii_wifi_state_name(s_wifi->state));
}

static void poll_net(void)
{
    int64_t now = esp_timer_get_time();
    if (s_net_err == GIII_OK) {
        giii_wifi_esp_poll(s_wifi, now);
    }
    if (s_net != NULL) {
        giii_net_tick(s_net, now);
    }
    if (s_ble != NULL) {
        giii_ble_esp_poll(s_ble);
    }
    int64_t t = s_sntp_epoch;
    if (t != 0) {
        s_sntp_epoch = 0;
        giii_clock_set(&s_clock, t, 0, GIII_TIME_NETWORK);
        giii_jobs_event(s_jobs, GIII_JOBEV_TIME_SET, 0);
    }
}

/*
 * Sensors (#16): BMI270 (+ BMM150 on its aux bus) and LTR-553 behind the
 * sensor service. Read from the 10 ms OS loop, so motion sensors top out at
 * 100 Hz until FIFO reads are added. Auto-brightness is off by default.
 */
static bool wifi_online(void)
{
    return s_wifi != NULL && s_wifi->state == GIII_WIFI_ONLINE;
}

static void delay_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms) > 0 ? pdMS_TO_TICKS(ms) : 1);
}

static giii_err_t sensor_rate(void *ctx, uint8_t sensor, uint16_t hz, uint16_t *actual)
{
    (void)ctx;
    *actual = 0;
    switch (sensor) {
    case GIII_SENSOR_ACCEL:
        return giii_bmi270_accel(&s_imu, hz, actual);
    case GIII_SENSOR_GYRO:
        return giii_bmi270_gyro(&s_imu, hz, actual);
    case GIII_SENSOR_MAG:
        *actual = hz > 0 ? 10 : 0; /* BMM150 normal mode, 10 Hz */
        return hz > 0 ? GIII_OK : giii_bmm150_sleep(&s_mag);
    case GIII_SENSOR_LIGHT:
    case GIII_SENSOR_PROXIMITY: {
        bool als = sensor == GIII_SENSOR_LIGHT ? hz > 0 : s_sensors->st[GIII_SENSOR_LIGHT].running;
        bool ps =
            sensor == GIII_SENSOR_PROXIMITY ? hz > 0 : s_sensors->st[GIII_SENSOR_PROXIMITY].running;
        *actual = hz > 0 ? (sensor == GIII_SENSOR_LIGHT ? 2 : 10) : 0;
        return giii_ltr553_power(&s_board.dev[GIII_HW_LIGHT], als, ps);
    }
    default:
        return GIII_ERR_UNSUPPORTED;
    }
}

static void sensor_sample(void *ctx, giii_owner_t owner, uint16_t sub,
                          const giii_sensor_sample_t *smp)
{
    (void)ctx;
    lua_glue_sensor_sample(owner, sub, smp); /* giii.sensors.read (#10) */
    /* SDK delivery comes with #27; until then samples reach the app queue as a packed event */
    giii_event_t e = {.type = GIII_EVT_SENSOR,
                      .key = (uint16_t)(0x100 | smp->sensor), /* coalesce per sensor */
                      .handle = sub,
                      .a = smp->quality,
                      .b = (int32_t)smp->missed,
                      .t_us = smp->t_us};
    giii_sup_post(s_sup, owner, &e);
}

static void sensor_event(void *ctx, giii_owner_t owner, uint16_t sub, uint8_t ev, int32_t value)
{
    (void)ctx;
    giii_event_t e = {.type = GIII_EVT_SENSOR,
                      .handle = sub,
                      .a = 0x1000 | ev,
                      .b = value,
                      .t_us = esp_timer_get_time()};
    giii_sup_post(s_sup, owner, &e);
}

static void on_brightness(void *ctx, uint8_t level)
{
    (void)ctx;
    if (s_power->state == GIII_PWR_ACTIVE && s_board.dev[GIII_HW_PMIC].status == GIII_DEV_OK) {
        giii_axp2101_backlight(&s_board.dev[GIII_HW_PMIC], level);
    }
}

static void start_sensors(void)
{
    s_sensors =
        heap_caps_malloc_prefer(sizeof(*s_sensors), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    ESP_ERROR_CHECK(s_sensors != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    if (s_board.dev[GIII_HW_IMU].status == GIII_DEV_OK) {
        s_imu_ok = giii_bmi270_init(&s_imu, &s_board.dev[GIII_HW_IMU], delay_ms) == GIII_OK;
        s_mag_ok = s_imu_ok && giii_bmm150_init(&s_mag, &s_imu) == GIII_OK;
    }
    if (s_board.dev[GIII_HW_LIGHT].status == GIII_DEV_OK) {
        s_als_ok = giii_ltr553_init(&s_board.dev[GIII_HW_LIGHT]) == GIII_OK;
    }
    giii_sensors_config_t cfg = {
        .hw = {.rate = sensor_rate,
               .max_hz = {0, s_imu_ok ? 100 : 0, s_imu_ok ? 100 : 0, s_mag_ok ? 10 : 0,
                          s_als_ok ? 2 : 0, s_als_ok ? 10 : 0, 0}},
        .sup = s_sup,
        .deliver = sensor_sample,
        .deliver_event = sensor_event,
        .on_brightness = on_brightness,
    };
    giii_sensors_init(s_sensors, &cfg);
    giii_sensors_attach(s_sensors);
    ESP_LOGI(TAG, "sensors: imu %s, mag %s, light/proximity %s", s_imu_ok ? "ok" : "no",
             s_mag_ok ? "ok" : "no", s_als_ok ? "ok" : "no");
}

static void poll_sensors(void)
{
    int64_t now = esp_timer_get_time();
    giii_sensors_t *ss = s_sensors;
    if (ss->st[GIII_SENSOR_ACCEL].running || ss->st[GIII_SENSOR_GYRO].running) {
        int16_t a[3], g[3];
        if (giii_bmi270_read(&s_imu, a, g, NULL) != GIII_OK) {
            giii_sensors_fault(ss, GIII_SENSOR_ACCEL, GIII_ERR_IO, now);
            giii_sensors_fault(ss, GIII_SENSOR_GYRO, GIII_ERR_IO, now);
        } else {
            float va[4] = {giii_bmi270_acc_ms2(&s_imu, a[0]), giii_bmi270_acc_ms2(&s_imu, a[1]),
                           giii_bmi270_acc_ms2(&s_imu, a[2]), 0};
            float vg[4] = {giii_bmi270_gyr_rads(&s_imu, g[0]), giii_bmi270_gyr_rads(&s_imu, g[1]),
                           giii_bmi270_gyr_rads(&s_imu, g[2]), 0};
            giii_sensors_push(ss, GIII_SENSOR_GYRO, now, vg, 0);
            giii_sensors_push(ss, GIII_SENSOR_ACCEL, now, va, 0);
        }
    }
    static int64_t next_mag, next_ps, next_als;
    if (ss->st[GIII_SENSOR_MAG].running && now >= next_mag) {
        next_mag = now + 100000;
        float ut[4] = {0};
        giii_err_t err = giii_bmm150_read(&s_mag, ut);
        if (err == GIII_OK) {
            giii_sensors_push(ss, GIII_SENSOR_MAG, now, ut, 0);
        } else if (err != GIII_ERR_AGAIN) {
            giii_sensors_fault(ss, GIII_SENSOR_MAG, err, now);
        }
    }
    if (ss->st[GIII_SENSOR_PROXIMITY].running && now >= next_ps) {
        next_ps = now + 100000;
        uint16_t c;
        bool sat;
        if (giii_ltr553_ps(&s_board.dev[GIII_HW_LIGHT], &c, &sat) == GIII_OK) {
            float v[4] = {(float)c, sat ? 1.0f : 0.0f, 0, 0};
            giii_sensors_push(ss, GIII_SENSOR_PROXIMITY, now, v, 0);
        } else {
            giii_sensors_fault(ss, GIII_SENSOR_PROXIMITY, GIII_ERR_IO, now);
        }
    }
    if (ss->st[GIII_SENSOR_LIGHT].running && now >= next_als) {
        next_als = now + 500000;
        float v[4] = {0};
        if (giii_ltr553_lux(&s_board.dev[GIII_HW_LIGHT], &v[0]) == GIII_OK) {
            giii_sensors_push(ss, GIII_SENSOR_LIGHT, now, v, 0);
        } else {
            giii_sensors_fault(ss, GIII_SENSOR_LIGHT, GIII_ERR_IO, now);
        }
    }
    giii_sensors_tick(ss, now);
}

/*
 * Camera (#15): GC0308 over esp32-camera, started only while an app holds it.
 * Load flags (Wi-Fi traffic, recording) decide which modes are offered.
 */
static void camera_event(void *ctx, giii_owner_t owner, uint8_t ev, uint16_t frame, int32_t value,
                         giii_err_t err)
{
    (void)ctx;
    giii_event_t e = {.type = GIII_EVT_USER + 2, /* placeholder until the SDK camera events (#27) */
                      .handle = frame,
                      .a = ev,
                      .b = ev == GIII_CAM_EV_STOPPED ? err : value,
                      .t_us = esp_timer_get_time()};
    giii_sup_post(s_sup, owner, &e);
}

static void camera_indicator(void *ctx, bool in_use)
{
    (void)ctx;
    ESP_LOGI(TAG, "camera %s", in_use ? "IN USE" : "idle"); /* status bar indicator: #22 */
}

static uint32_t camera_psram(void *ctx)
{
    (void)ctx;
    return (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
}

static void start_camera(void)
{
    if (s_board.dev[GIII_HW_CAMERA].status != GIII_DEV_OK) {
        ESP_LOGI(TAG, "camera: not fitted (%s)", giii_board_variant_name(s_board.variant));
        return;
    }
    s_camera =
        heap_caps_malloc_prefer(sizeof(*s_camera), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    ESP_ERROR_CHECK(s_camera != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    giii_camera_config_t cfg = {.sup = s_sup,
                                .deliver = camera_event,
                                .indicator = camera_indicator,
                                .free_psram = camera_psram};
    giii_camera_esp_backend(&cfg.backend);
    giii_camera_init(s_camera, &cfg);
    giii_camera_attach(s_camera);
}

static void poll_camera(void)
{
    if (s_camera == NULL) {
        return;
    }
    uint8_t load = 0;
    if (s_net != NULL) {
        for (int i = 0; i < GIII_NET_MAX_SOCKETS; i++) {
            load |= s_net->s[i].used ? GIII_LOAD_WIFI : 0;
        }
    }
    load |= giii_audio_mic_in_use(s_audio) ? GIII_LOAD_RECORDING : 0;
    load |= sd_glue_busy() ? GIII_LOAD_SD : 0;
    giii_camera_set_load(s_camera, load);
    giii_camera_esp_poll(s_camera, esp_timer_get_time());
}

#if CONFIG_GIII_MEASURE_ENABLE
static giii_err_t selftest_job(void *ctx, const giii_job_t *job, const giii_job_run_t *info)
{
    (void)job;
    (void)info;
    uint32_t *n = ctx;
    *n += 1;
    return GIII_OK;
}

static int64_t s_selftest_now;

static int64_t selftest_clock(void *ctx)
{
    (void)ctx;
    return s_selftest_now;
}

/* Ten years in a drawer on a private clock: missed runs are counted, not replayed. */
static bool time_selftest(void)
{
    giii_platform_t plat = {.monotonic_us = selftest_clock};
    giii_clock_t *c = heap_caps_malloc(sizeof(*c), MALLOC_CAP_DEFAULT);
    giii_jobs_t *js = heap_caps_malloc(sizeof(*js), MALLOC_CAP_DEFAULT);
    bool ok = c != NULL && js != NULL;
    if (ok) {
        uint32_t runs = 0;
        giii_clock_init(c, &plat);
        giii_clock_set(c, 1791158400LL, 0, GIII_TIME_RTC);
        giii_jobs_init(js, c, selftest_job, &runs, 4);
        giii_job_spec_t s = {.name = "selftest",
                             .trigger = GIII_JOB_EVERY,
                             .late = GIII_LATE_CATCH_UP,
                             .max_catch_up = 4,
                             .interval_s = 60};
        ok = giii_jobs_add(js, 1, "dev.giiicon.selftest", &s, NULL, NULL, 0) == GIII_OK;
        s_selftest_now += 10LL * 366 * 86400 * 1000000;
        int64_t t0 = esp_timer_get_time();
        giii_jobs_tick(js, 0);
        ok = ok && runs == 4 && esp_timer_get_time() - t0 < 100000;
    }
    heap_caps_free(c);
    heap_caps_free(js);
    return ok;
}
#endif

/* Launches the builtin hello app through the supervisor and runs it to completion. */
static int run_builtin_app(void)
{
    giii_owner_t id;
    char why[96];
    giii_err_t err = giii_sup_launch(s_sup, &s_hello, true, &id, why, sizeof(why));
    if (err != GIII_OK) {
        ESP_LOGE(TAG, "launch failed: %s (%s)", giii_err_name(err), why);
        return -1;
    }
    for (int i = 0; i < 100; i++) {
        giii_sup_tick(s_sup);
        giii_app_instance_t *a = giii_sup_app(s_sup, id);
        if (a->state == GIII_APP_STOPPED || a->state == GIII_APP_FAILED) {
            return a->exit_reason == GIII_OK ? 0 : 1;
        }
    }
    return -1;
}

#if CONFIG_GIII_MEASURE_ENABLE
/* WASM (#9): the same module the host tests use starts, then is stopped from a busy loop. */
static void wasm_selftest(giii_measure_t *m)
{
    extern const uint8_t wasm_start[] asm("_binary_selftest_wasm_start");
    extern const uint8_t wasm_end[] asm("_binary_selftest_wasm_end");
    static giii_app_desc_t d;
    d = (giii_app_desc_t){.id = "dev.giiicon.selftest.wasm",
                          .sdk_min = GIII_SDK_VERSION,
                          .runtime = "wasm",
                          .mem_request = 88 * 1024, /* fits QEMU's PSRAM-less pool too */
                          .mem_min = 88 * 1024,
                          .image = wasm_start,
                          .image_size = (size_t)(wasm_end - wasm_start)};
    giii_owner_t id = GIII_OWNER_NONE;
    char why[160] = "";
    int64_t t0 = esp_timer_get_time();
    giii_err_t err = giii_sup_launch(s_sup, &d, false, &id, why, sizeof(why));
    for (int i = 0; err == GIII_OK && i < 4; i++) {
        giii_sup_tick(s_sup);
    }
    giii_app_instance_t *a = err == GIII_OK ? giii_sup_app(s_sup, id) : NULL;
    bool up = a != NULL && a->state == GIII_APP_BACKGROUND;
    giii_measure_value(m, "wasm.start", (double)(esp_timer_get_time() - t0), "us");
    giii_measure_result(m, "wasm.start", up, up ? "module validated and started" : why);
    bool stopped = false;
    if (up) {
        giii_event_t ev = {.type = 128};
        (void)giii_sup_post(s_sup, id, &ev);
        int64_t t1 = esp_timer_get_time();
        for (int i = 0; i < 4 && a->state != GIII_APP_FAILED; i++) {
            giii_sup_tick(s_sup);
        }
        stopped = a->state == GIII_APP_FAILED && a->exit_reason == GIII_ERR_TIMEOUT;
        giii_measure_value(m, "wasm.runaway_stop", (double)(esp_timer_get_time() - t1), "us");
    }
    giii_measure_result(m, "wasm.runaway_stopped", stopped,
                        "busy loop stopped by the instruction budget");
}

/*
 * Lua (#10): a bundle built here starts, a busy handler is stopped by the instruction
 * budget, and nested pcalls show how much of the OS task's stack each C level costs.
 */
static giii_owner_t lua_launch(giii_app_desc_t *d, uint8_t *buf, size_t cap, const char *src,
                               char *why, size_t why_len)
{
    size_t off = 0;
    giii_owner_t id = GIII_OWNER_NONE;
    if (!giii_lua_bundle_begin(buf, cap, &off) ||
        !giii_lua_bundle_add(buf, cap, &off, "main.lua", src, strlen(src))) {
        return id;
    }
    *d = (giii_app_desc_t){.id = "dev.giiicon.selftest.lua",
                           .sdk_min = GIII_SDK_VERSION,
                           .runtime = "lua",
                           .entry = "main.lua",
                           .mem_request = 64 * 1024,
                           .mem_min = 64 * 1024,
                           .image = buf,
                           .image_size = off};
    if (giii_sup_launch(s_sup, d, false, &id, why, why_len) != GIII_OK) {
        return GIII_OWNER_NONE;
    }
    for (int i = 0; i < 4; i++) {
        giii_sup_tick(s_sup);
    }
    return id;
}

static void lua_selftest(giii_measure_t *m)
{
    static giii_app_desc_t d;
    uint8_t *buf = malloc(1024); /* the bundle; the runtime keeps its own copy */
    const size_t cap = 1024;
    char why[160] = "";
    if (buf == NULL) {
        giii_measure_result(m, "lua.start", false, "no memory for the bundle");
        return;
    }
    int64_t t0 = esp_timer_get_time();
    giii_owner_t id = lua_launch(&d, buf, cap,
                                 "local n = 0\n"
                                 "for i = 1, 1000 do n = n + i end\n"
                                 "assert(n == 500500 and giii.abi_version() == 1)\n"
                                 "giii.on('event', function() while true do end end)\n",
                                 why, sizeof(why));
    giii_app_instance_t *a = id != GIII_OWNER_NONE ? giii_sup_app(s_sup, id) : NULL;
    bool up = a != NULL && a->state == GIII_APP_BACKGROUND;
    giii_measure_value(m, "lua.start", (double)(esp_timer_get_time() - t0), "us");
    giii_measure_result(m, "lua.start", up, up ? "bundle checked, compiled and started" : why);
    bool stopped = false;
    if (up) {
        giii_event_t ev = {.type = 128};
        (void)giii_sup_post(s_sup, id, &ev);
        int64_t t1 = esp_timer_get_time();
        for (int i = 0; i < 4 && a->state != GIII_APP_FAILED; i++) {
            giii_sup_tick(s_sup);
        }
        stopped = a->state == GIII_APP_FAILED && a->exit_reason == GIII_ERR_TIMEOUT;
        giii_measure_value(m, "lua.runaway_stop", (double)(esp_timer_get_time() - t1), "us");
    }
    giii_measure_result(m, "lua.runaway_stopped", stopped,
                        "busy loop stopped by the instruction budget");

    /* C stack: each nested pcall is one C level; past LUAI_MAXCCALLS Lua refuses with an error */
    static const int depths[] = {4, 24, 200};
    size_t free_after[3] = {0, 0, 0};
    bool refused = false;
    for (int k = 0; k < 3; k++) {
        char src[200];
        (void)snprintf(src, sizeof(src),
                       "local function nest(n) if n > 0 then local ok, e = pcall(nest, n - 1)\n"
                       "  if not ok then error(e, 0) end end end\n"
                       "local ok, e = pcall(nest, %d)\n"
                       "giii.log(1, ok and 'nested' or e)\n",
                       depths[k]);
        (void)lua_glue_stack_min_free(true);
        giii_owner_t sid = lua_launch(&d, buf, cap, src, why, sizeof(why));
        free_after[k] = lua_glue_stack_min_free(false); /* the Lua stack (lua_glue.c) */
        giii_app_instance_t *s = sid != GIII_OWNER_NONE ? giii_sup_app(s_sup, sid) : NULL;
        if (k == 2) {
            refused = s != NULL && s->state == GIII_APP_BACKGROUND; /* the error was caught */
        }
        if (s != NULL) {
            (void)giii_sup_stop(s_sup, sid, GIII_OK);
            for (int i = 0; i < 4; i++) {
                giii_sup_tick(s_sup);
            }
        }
    }
    double per_level =
        (double)((int)free_after[0] - (int)free_after[1]) / (double)(depths[1] - depths[0]);
    giii_measure_value(m, "lua.cstack_per_level", per_level, "B");
    giii_measure_value(m, "lua.cstack_free", (double)free_after[2], "B");
    giii_measure_result(
        m, "lua.cstack", refused && free_after[2] > 2048,
        "200 nested pcalls stop at LUAI_MAXCCALLS with > 2 KB of the Lua stack left");
    free(buf);
}

/*
 * Native ELF (#11): the real hello.elf (tests/fixtures/native) is checked, loaded by
 * elf_loader, runs (it logs through snprintf and giii_log, resolved against the native ABI)
 * and is unloaded; executable and internal memory must come back. Its Native Trust is
 * granted for this identity only and forgotten afterwards.
 */
static void native_selftest(giii_measure_t *m)
{
    extern const uint8_t elf_start[] asm("_binary_hello_elf_start");
    extern const uint8_t elf_end[] asm("_binary_hello_elf_end");
    static giii_app_desc_t d;
    d = (giii_app_desc_t){.id = "dev.giiicon.selftest.native",
                          .publisher_key = "local:selftest",
                          .origin = GIII_ORIGIN_LOCAL,
                          .sdk_min = GIII_SDK_VERSION,
                          .runtime = "native-elf",
                          .mem_request = 32 * 1024,
                          .mem_min = 32 * 1024,
                          .permissions = GIII_PERM_NATIVE,
                          .image = elf_start,
                          .image_size = (size_t)(elf_end - elf_start)};
    char why[160] = "";
    /* a broken copy is refused before anything is loaded */
    uint8_t *bad = malloc(d.image_size);
    giii_native_info_t info;
    bool refused = false;
    if (bad != NULL) {
        memcpy(bad, elf_start, d.image_size);
        bad[18] = 0x3E; /* e_machine: x86-64 */
        refused = giii_native_inspect(bad, d.image_size, NULL, &info, why, sizeof(why)) ==
                  GIII_ERR_INCOMPATIBLE;
        free(bad);
    }
    giii_measure_result(m, "native.refuse_bad", refused, "an ELF for another CPU is refused");
    giii_identity_t who;
    bool trusted =
        giii_trust_identity_of(&d, &who) == GIII_OK &&
        giii_trust_answer(s_trust, &who, GIII_PERM_NATIVE, GIII_PERM_NATIVE, true) == GIII_OK;
    size_t exec0 = heap_caps_get_free_size(MALLOC_CAP_EXEC);
    size_t int0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    giii_owner_t id = GIII_OWNER_NONE;
    int64_t t0 = esp_timer_get_time();
    giii_err_t err =
        trusted ? giii_sup_launch(s_sup, &d, false, &id, why, sizeof(why)) : GIII_ERR_DENIED;
    for (int i = 0; err == GIII_OK && i < 4; i++) {
        giii_sup_tick(s_sup);
    }
    giii_app_instance_t *a = err == GIII_OK ? giii_sup_app(s_sup, id) : NULL;
    bool up = a != NULL && a->state == GIII_APP_BACKGROUND;
    giii_measure_value(m, "native.load", (double)(esp_timer_get_time() - t0), "us");
    giii_measure_value(m, "native.exec_used",
                       (double)exec0 - (double)heap_caps_get_free_size(MALLOC_CAP_EXEC), "B");
    giii_measure_result(m, "native.load", up,
                        up ? "checked, relocated, giii_native_main and START ran" : why);
    bool clean = false;
    if (up) {
        (void)giii_sup_stop(s_sup, id, GIII_OK);
        for (int i = 0; i < 6 && a->state != GIII_APP_STOPPED; i++) {
            giii_sup_tick(s_sup);
        }
        long exec_d = (long)exec0 - (long)heap_caps_get_free_size(MALLOC_CAP_EXEC);
        long int_d = (long)int0 - (long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        giii_measure_value(m, "native.unload_leak_exec", (double)exec_d, "B");
        giii_measure_value(m, "native.unload_leak_internal", (double)int_d, "B");
        clean = a->state == GIII_APP_STOPPED && exec_d <= 0 && int_d < 256;
    }
    giii_measure_result(m, "native.unload_clean", clean,
                        "after unload, executable and internal RAM are back");
    if (trusted) {
        (void)giii_trust_forget(s_trust, &who);
    }
}

static void run_boot_suite(int64_t app_main_us)
{
    giii_measure_t m;
    giii_measure_begin(&m, giii_platform_default(), "boot");
    giii_measure_meta(&m);
    giii_measure_value(&m, "boot.app_main", (double)app_main_us, "us");

    uint32_t flash_bytes = 0;
    esp_flash_get_size(NULL, &flash_bytes);
    giii_measure_value(&m, "flash.size", (double)flash_bytes, "B");
    giii_measure_result(&m, "flash.size_matches_board", flash_bytes == 16u * 1024u * 1024u,
                        "CoreS3 Lite has 16MB flash");

#if CONFIG_SPIRAM
    size_t psram_bytes = esp_psram_is_initialized() ? esp_psram_get_size() : 0;
#else
    size_t psram_bytes = 0;
#endif
    giii_measure_value(&m, "psram.size", (double)psram_bytes, "B");
    giii_measure_result(&m, "psram.present", psram_bytes > 0, "CoreS3 Lite has 8MB PSRAM");

    /* Board bring-up: every on-board device, so a log shows what this unit has. */
    for (int i = 0; i < GIII_HW_COUNT; i++) {
        char name[40];
        snprintf(name, sizeof(name), "hw.%s", giii_hw_name((giii_hw_t)i));
        giii_measure_value(&m, name, s_board.dev[i].status, "status");
    }
    giii_measure_result(&m, "board.identified", s_board_err == GIII_OK,
                        giii_board_variant_name(s_board.variant));
    giii_measure_value(&m, "lcd.variant", s_board.lcd, "1=C,2=E");
    giii_measure_value(&m, "lcd.full_flush", (double)s_full_flush_us, "us");
    giii_measure_result(&m, "input.reserved_home", input_selftest(),
                        "HOME reserved, focus switch releases held keys (private router)");
    giii_measure_result(&m, "input.touch", s_touch_err == GIII_OK, "FT6336 touch front end");
    double render_us = 0;
    giii_measure_result(&m, "sensor.imu", s_imu_ok,
                        "BMI270 microcode loaded (INTERNAL_STATUS ok), BMM150 via aux");
    giii_measure_result(
        &m, "net.wifi_driver", s_net_err == GIII_OK,
        "Wi-Fi station driver initialised (radio stays off until a network is saved)");
    giii_measure_result(&m, "time.rtc_valid", s_rtc_err == GIII_OK,
                        "BM8563 kept time (VL clear); otherwise the clock stays unknown");
    giii_measure_result(&m, "time.jobs_bounded", time_selftest(),
                        "10 years of missed runs computed in one tick (private clock)");
    giii_measure_result(&m, "audio.mixer", audio_selftest(&render_us),
                        "8 voices render inside half a 256-frame block (private mixer)");
    giii_measure_value(&m, "audio.render_8voices_256f", render_us, "us");
    giii_measure_result(&m, "audio.i2s", s_audio_err == GIII_OK,
                        "AW88298 + ES7210 full-duplex I2S started");
    giii_measure_result(&m, "display.boot_screen", s_display_err == GIII_OK,
                        "panel init + compositor + built-in font");

    giii_measure_memory(&m, "boot");
    giii_measure_tasks(&m);

    giii_measure_marker(true);
    int64_t t0 = esp_timer_get_time();
    int rc = run_builtin_app();
    int64_t t1 = esp_timer_get_time();
    giii_measure_marker(false);
    giii_measure_value(&m, "app.hello.run", (double)(t1 - t0), "us");
    giii_measure_result(&m, "app.hello.exit_zero", rc == 0, "builtin SDK app returned 0");
    wasm_selftest(&m);
    lua_selftest(&m);
    native_selftest(&m);
    ota_glue_selftest(&m);
    giii_sup_diag_t diag;
    giii_sup_diag(s_sup, &diag);
    giii_measure_value(&m, "sup.handles_used", diag.handles_used, "");
    giii_measure_value(&m, "sup.mem_pool", diag.mem_pool, "B");
    giii_measure_result(&m, "sup.no_leaks_after_app",
                        diag.handles_used == 0 && diag.mem_committed == 0,
                        "all handles and budget reclaimed");

    /* Save slot round trip on the real FATFS stack (power-cut cases are host-tested). */
    bool save_ok = false;
    if (s_sysfs_ok) {
        giii_saves_t saves;
        static const char payload[] = "giiicon-selftest";
        char back[sizeof(payload)];
        giii_save_info_t info;
        int64_t s0 = esp_timer_get_time();
        save_ok = giii_saves_init(&saves, &s_sysfs, "/data/dev.giiicon.selftest", 2) == GIII_OK &&
                  giii_save_write(&saves, "boot", 1, payload, sizeof(payload)) == GIII_OK;
        int64_t s1 = esp_timer_get_time();
        save_ok = save_ok && giii_save_read(&saves, "boot", back, sizeof(back), &info) == GIII_OK &&
                  memcmp(back, payload, sizeof(payload)) == 0;
        giii_measure_value(&m, "storage.save_write", (double)(s1 - s0), "us");
        giii_measure_value(&m, "storage.save_generation", info.generation, "");
    }
    giii_measure_result(&m, "storage.internal_save_roundtrip", save_ok,
                        "write+read a save slot on the internal FAT partition");

    /* Package install → integrity check on Xtensa (Ed25519 + SHA-256 + transaction). */
    bool pkg_ok = false;
    if (s_sysfs_ok) {
        extern const uint8_t golden_start[] asm("_binary_hello_signed_giii_start");
        extern const uint8_t golden_end[] asm("_binary_hello_signed_giii_end");
        int fd = s_sysfs.open(s_sysfs.ctx, "/staging/selftest.giii",
                              GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
        bool staged = fd >= 0 && giii_fs_write_all(&s_sysfs, fd, golden_start,
                                                   (size_t)(golden_end - golden_start)) == GIII_OK;
        if (fd >= 0) {
            s_sysfs.close(s_sysfs.ctx, fd);
        }
        /* ~3 KB each: on the heap, never static DRAM or the main task stack */
        giii_pkgmgr_t *pmp =
            heap_caps_malloc_prefer(sizeof(*pmp), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        giii_install_result_t *resp =
            heap_caps_calloc_prefer(1, sizeof(*resp), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        ESP_ERROR_CHECK(pmp != NULL && resp != NULL ? ESP_OK : ESP_ERR_NO_MEM);
#define pm (*pmp)
#define res (*resp)
        giii_install_opts_t opts = {.origin = GIII_ORIGIN_LOCAL, .allow_downgrade = true};
        int64_t p0 = esp_timer_get_time();
        giii_err_t err =
            staged ? giii_pkgmgr_init(&pm, &s_sysfs, &s_sysfs, "/data/dev.giiicon.os/pkgdb")
                   : GIII_ERR_IO;
        if (err == GIII_OK) {
            err = giii_pkgmgr_install(&pm, "/staging/selftest.giii", &opts, &res);
            if (err == GIII_ERR_EXISTS) {
                err = GIII_OK; /* installed on a previous boot */
            }
        }
        int64_t p1 = esp_timer_get_time();
        char why[96] = "";
        if (err == GIII_OK) {
            err = giii_pkgmgr_verify(&pm, "dev.giiicon.tests.hello", why, sizeof(why));
        }
        int64_t p2 = esp_timer_get_time();
        pkg_ok = err == GIII_OK;
        if (!pkg_ok) {
            ESP_LOGE(TAG, "package self-test: %s %s %s", giii_err_name(err), res.why, why);
        }
        giii_measure_value(&m, "pkg.install", (double)(p1 - p0), "us");
        giii_measure_value(&m, "pkg.verify", (double)(p2 - p1), "us");
        giii_pkgmgr_deinit(&pm);
#undef pm
#undef res
        heap_caps_free(pmp);
        heap_caps_free(resp);
    }
    giii_measure_result(&m, "pkg.install_verify_signed", pkg_ok,
                        "install + verify a signed golden package on internal FAT");

    giii_measure_memory(&m, "after-app");
    giii_measure_end(&m);
}
#endif

/* Internal RAM is the scarce pool (DMA, stacks, flash-safe code): one line per boot stage. */
static void log_internal_heap(const char *stage)
{
    ESP_LOGI(TAG, "heap after %s: internal free %u, largest %u", stage,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

void app_main(void)
{
    int64_t app_main_us = esp_timer_get_time();
    const giii_build_info_t *info = giii_build_info();
    ESP_LOGI(TAG, "GiiiCon build %s (%s%s) profile=%s board=%s idf=%s", info->build_id,
             info->git_sha, info->git_dirty ? ", dirty" : "", info->profile, info->board,
             info->idf_version);
    start_hal();
    log_internal_heap("hal");
    (void)safe_key(); /* forget a press latched while powering on */
    start_display();
    log_internal_heap("display");
    start_os(); /* sizes the app memory pool: before NVS takes its share */
    log_internal_heap("os");
    ota_glue_early();
    ota_glue_decide_t boot = {.settings_corrupt = !s_sysfs_ok ||
                                                  s_settings_err == GIII_ERR_CORRUPT ||
                                                  s_settings_err == GIII_ERR_IO,
                              .storage_ok = s_sysfs_ok,
                              .safe_key = safe_key,
                              .recovery_requested = shell_glue_recovery_requested()};
    ota_glue_decide(&boot);
    if (s_sysfs_ok && secret_glue_start(&s_sysfs) != GIII_OK) {
        ESP_LOGW(TAG, "secret storage unavailable; credentials will not be persisted");
    }
    if (giii_storage_init_named(&s_sd_storage, s_sup, s_sd_usage, 0, "giii.storage.sd") ==
        GIII_OK) {
        sd_glue_start(&s_sd_storage);
    }
    start_input();
    log_internal_heap("input");
    start_audio();
    log_internal_heap("audio");
    start_time();
    log_internal_heap("time");
    start_net();
    log_internal_heap("net");
    start_sensors();
    log_internal_heap("sensors");
    start_camera();
    log_internal_heap("camera");
    wasm_glue_config_t wasm = {.sup = s_sup,
                               .comp = s_display_err == GIII_OK ? &s_comp : NULL,
                               .audio = s_audio_err == GIII_OK ? s_audio : NULL,
                               .camera = s_camera,
                               .board = &s_board};
    wasm_glue_start(&wasm);
    lua_glue_config_t lua = {.sup = s_sup,
                             .storage = sd_glue_present() ? &s_sd_storage
                                                          : (s_sysfs_ok ? &s_storage : NULL),
                             .sensors = s_sensors,
                             .audio = s_audio_err == GIII_OK ? s_audio : NULL};
    lua_glue_start(&lua);
    log_internal_heap("lua");
    native_glue_config_t native = {.sup = s_sup,
                                   .services = lua_glue_host(),
                                   .sysfs = s_sysfs_ok ? &s_sysfs : NULL,
                                   .safe_mode = ota_glue_safe_mode()};
    native_glue_start(&native);

#if CONFIG_GIII_MEASURE_ENABLE
    run_boot_suite(app_main_us);
#else
    (void)app_main_us;
    int rc = run_builtin_app();
    if (rc != 0) {
        ESP_LOGW(TAG, "builtin app exited with %d", rc);
    }
#endif

    /* After the boot suite: its package self-test opens the same package DB. */
    usb_glue_config_t usb = {.sup = s_sup,
                             .trust = s_trust,
                             .comp = s_display_err == GIII_OK ? &s_comp : NULL,
                             .pkgfs =
                                 sd_glue_present() ? sd_glue_fs() : (s_sysfs_ok ? &s_sysfs : NULL),
                             .sysfs = &s_sysfs,
                             .board = &s_board};
    usb_glue_start(&usb);
    log_internal_heap("usb");
    otg_glue_config_t otg = {.sup = s_sup, .input = s_input, .board = &s_board, .power = s_power};
    otg_glue_start(&otg); /* after the transport: it knows which modes this build has */
    bus_glue_config_t busc = {
        .board = &s_board,
        .input = s_input,
        .saves = s_sysfs_ok ? &s_os_saves : NULL,
#if CONFIG_GIII_PROFILE_HARDWARE_TEST
        .hardware_test = true,
#endif
        .pocket_pad = POCKET_PAD_ON,
    };
    bus_glue_start(&busc); /* after the package manager: profiles name driver packages */
    store_glue_config_t store = {
        .sysfs = s_sysfs_ok ? &s_sysfs : NULL, .clock = &s_clock, .online = wifi_online};
    store_glue_start(&store);
    log_internal_heap("store");
    shell_glue_config_t shell = {.sup = s_sup,
                                 .comp = s_display_err == GIII_OK ? &s_comp : NULL,
                                 .audio = s_audio_err == GIII_OK ? s_audio : NULL,
                                 .camera = s_camera,
                                 .wifi = s_wifi,
                                 .input = s_input,
                                 .media_storage = &s_sd_storage,
                                 .power = s_power,
                                 .clock = &s_clock,
                                 .board = &s_board,
                                 .sysfs = s_sysfs_ok ? &s_sysfs : NULL,
                                 .saves = s_sysfs_ok ? &s_os_saves : NULL,
                                 .trust = s_trust,
                                 .safe_mode = ota_glue_safe_mode()};
    ext_glue_config_t ext = {
        .sup = s_sup, .saves = s_sysfs_ok ? &s_os_saves : NULL, .safe_mode = ota_glue_safe_mode()};
    ext_glue_start(&ext); /* before the shell: it lists and shows what packages contribute */
    shell_glue_start(&shell);
    if (s_boot_layer != 0) {
        (void)giii_comp_remove(&s_comp, GIII_OWNER_OS, s_boot_layer);
        s_boot_layer = 0;
    }
    log_internal_heap("shell");
    if (ota_glue_safe_mode()) {
        char msg[200];
        (void)snprintf(msg, sizeof(msg),
                       "セーフモード（%s）。ネイティブアプリと自動起動は読み込んでいません。"
                       "再起動すると通常に戻ります",
                       ota_glue_safe_why());
        shell_glue_notify(GIII_ERR_UNAVAILABLE, msg);
    } else if (ota_glue_notice()[0] != '\0') {
        shell_glue_notify(GIII_OK, ota_glue_notice());
    }
    if (native_glue_disabled_now()[0] != '\0') {
        /* "damaged: remove it and install it again" is what re-enables it (#11) */
        shell_glue_notify(GIII_ERR_CORRUPT, native_glue_disabled_now());
    }

#if CONFIG_GIII_MEASURE_ENABLE
    /* Periodic heap snapshots make long soak logs comparable over time. */
    giii_measure_t soak;
    giii_measure_begin(&soak, giii_platform_default(), "idle");
    int64_t next_snapshot = esp_timer_get_time() + 30 * 1000 * 1000;
#endif
    for (;;) {
        poll_input();
        giii_audio_tick(s_audio, esp_timer_get_time());
        poll_power();
        poll_net();
        poll_sensors();
        sd_glue_poll(esp_timer_get_time());
        poll_camera();
        usb_glue_poll(esp_timer_get_time());
        otg_glue_poll(esp_timer_get_time());
        bus_glue_poll(esp_timer_get_time());
        store_glue_poll(esp_timer_get_time());
        shell_glue_poll(esp_timer_get_time());
        ext_glue_poll(esp_timer_get_time(), shell_glue_at_home());
        lua_glue_poll(esp_timer_get_time());
        native_glue_poll(esp_timer_get_time());
        ota_glue_poll(esp_timer_get_time());
        giii_sup_tick(s_sup);
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
#if CONFIG_GIII_MEASURE_ENABLE
        if (esp_timer_get_time() >= next_snapshot) {
            giii_measure_memory(&soak, "idle");
            next_snapshot += 30 * 1000 * 1000;
        }
#endif
    }
}
