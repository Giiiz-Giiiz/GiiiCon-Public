#include <string.h>

#include "giii/hal/board.h"

static const char *const HW_NAMES[GIII_HW_COUNT] = {
    "pmic.axp2101", "ioexp.aw9523b", "touch.ft6336",  "rtc.bm8563",  "imu.bmi270",
    "mag.bmm150",   "light.ltr553",  "camera.gc0308", "amp.aw88298", "adc.es7210",
};
static const uint8_t HW_ADDR[GIII_HW_COUNT] = {0x34, 0x58, 0x38, 0x51, 0x69,
                                               0x10, 0x23, 0x21, 0x36, 0x40};

const char *giii_hw_name(giii_hw_t h)
{
    return (unsigned)h < GIII_HW_COUNT ? HW_NAMES[h] : "?";
}

const char *giii_board_variant_name(giii_board_variant_t v)
{
    switch (v) {
    case GIII_BOARD_CORES3:
        return "cores3";
    case GIII_BOARD_CORES3_NO_CAMERA:
        return "cores3-no-camera";
    default:
        return "unknown";
    }
}

/* Pin map: M5Unified / M5GFX / M5CoreS3 board support (see docs/hw/cores3-lite.md). */
static const giii_pin_t PINS[] = {
    {"i2c.int.sda", 12, "hal.i2c0", "camera SCCB"},
    {"i2c.int.scl", 11, "hal.i2c0", "camera SCCB"},
    {"i2c.int.irq", 21, "hal.ioexp", "AW9523 INTN (touch INT via P1_2)"},
    {"spi.sck", 36, "hal.spi2", "LCD + microSD"},
    {"spi.mosi", 37, "hal.spi2", "LCD + microSD"},
    {"spi.miso / lcd.dc", 35, "hal.spi2", "microSD MISO and LCD D/C: switched per transaction"},
    {"lcd.cs", 3, "display", NULL},
    {"sd.cs", 4, "storage.sd", NULL},
    {"lcd.rst", -1, "hal.ioexp", "AW9523 P1_1"},
    {"lcd.backlight", -1, "hal.pmic", "AXP2101 DLDO1"},
    {"i2s.mclk", 0, "audio", "strapping pin"},
    {"i2s.bck", 34, "audio", "speaker + mic"},
    {"i2s.ws", 33, "audio", "speaker + mic"},
    {"i2s.dout", 13, "audio", "AW88298"},
    {"i2s.din", 14, "audio", "ES7210"},
    {"cam.pclk", 45, "camera", NULL},
    {"cam.vsync", 46, "camera", NULL},
    {"cam.href", 38, "camera", NULL},
    {"cam.d0", 39, "camera", NULL},
    {"cam.d1", 40, "camera", NULL},
    {"cam.d2", 41, "camera", NULL},
    {"cam.d3", 42, "camera", NULL},
    {"cam.d4", 15, "camera", NULL},
    {"cam.d5", 16, "camera", NULL},
    {"cam.d6", 48, "camera", NULL},
    {"cam.d7", 47, "camera", NULL},
    {"usb.dm", 19, "usb", "USB-Serial/JTAG or OTG (one PHY)"},
    {"usb.dp", 20, "usb", "USB-Serial/JTAG or OTG (one PHY)"},
    {"port.a.scl", 1, "bus-broker", "external I2C (#26)"},
    {"port.a.sda", 2, "bus-broker", "external I2C (#26)"},
    {"port.b.1", 8, "bus-broker", "Pocket pad RIGHT"},
    {"port.b.2", 9, "bus-broker", "Pocket pad START; measure marker default (hardware-test only)"},
    {"port.c.1", 18, "bus-broker", "Pocket pad LEFT"},
    {"port.c.2", 17, "bus-broker", "Pocket pad B"},
    {"pad.option", 5, "input", "Pocket pad on the M-Bus (CONFIG_GIII_POCKET_PAD)"},
    {"pad.up", 6, "input", "Pocket pad on the M-Bus (CONFIG_GIII_POCKET_PAD)"},
    {"pad.a", 7, "input", "Pocket pad on the M-Bus (CONFIG_GIII_POCKET_PAD)"},
    {"pad.down", 10, "input", "Pocket pad on the M-Bus (CONFIG_GIII_POCKET_PAD)"},
};

static const giii_conflict_t CONFLICTS[] = {
    {"spi2: LCD and microSD",
     "one SPI host; GPIO35 is MISO for SD and D/C for the LCD, so LCD flushes and SD "
     "transfers are serialised by the bus lease and GPIO35 is re-routed for each"},
    {"i2s1: speaker and microphones",
     "AW88298 and ES7210 share BCK/WS/MCLK; full duplex needs one clock configuration"},
    {"usb: Serial/JTAG vs OTG", "one internal PHY; switching mode drops the other function"},
    {"i2c0: internal bus", "PMIC, IO expander, touch, RTC, IMU, light, camera SCCB, codec: one "
                           "owner, bounded timeouts, bus recovery on a stuck slave"},
    {"bmm150", "only reachable through the BMI270 aux interface; magnets in the case distort "
               "heading (quality is reported, not hidden)"},
    {"gpio0", "I2S MCLK and a boot strapping pin"},
    {"pocket pad: Port B / C",
     "the pad's RIGHT/START (GPIO8/9) and LEFT/B (GPIO18/17) are the Port B and C pins, so "
     "those ports are not lent to apps while CONFIG_GIII_POCKET_PAD is on"},
};

const giii_pin_t *giii_board_pins(size_t *count)
{
    *count = sizeof(PINS) / sizeof(PINS[0]);
    return PINS;
}

const giii_conflict_t *giii_board_conflicts(size_t *count)
{
    *count = sizeof(CONFLICTS) / sizeof(CONFLICTS[0]);
    return CONFLICTS;
}

giii_err_t giii_board_probe(giii_board_t *b, giii_i2c_bus_t *bus)
{
    memset(b, 0, sizeof(*b));
    for (int i = 0; i < GIII_HW_COUNT; i++) {
        giii_i2c_dev_init(&b->dev[i], bus, HW_NAMES[i], HW_ADDR[i]);
    }
    /* Order matters: the IO expander gates resets and the boost, the PMIC powers rails. */
    giii_err_t ioexp = giii_aw9523_init_cores3(&b->dev[GIII_HW_IOEXP]);
    giii_err_t pmic = giii_axp2101_init_cores3(&b->dev[GIII_HW_PMIC]);
    giii_ft6336_init(&b->dev[GIII_HW_TOUCH]);
    giii_bm8563_init(&b->dev[GIII_HW_RTC]);
    giii_i2c_probe(&b->dev[GIII_HW_IMU], 0x00, 0x24); /* BMI270 CHIP_ID */
    b->dev[GIII_HW_MAG].status =
        b->dev[GIII_HW_IMU].status == GIII_DEV_OK ? GIII_DEV_INDIRECT : GIII_DEV_ABSENT;
    giii_i2c_probe(&b->dev[GIII_HW_LIGHT], -1, 0);
    giii_i2c_probe(&b->dev[GIII_HW_CAMERA], 0x00, 0x9B); /* GC0308 chip id */
    giii_i2c_probe(&b->dev[GIII_HW_AMP], -1, 0);
    giii_i2c_probe(&b->dev[GIII_HW_ADC], -1, 0);
    if (ioexp == GIII_OK && pmic == GIII_OK) {
        b->variant = b->dev[GIII_HW_CAMERA].status == GIII_DEV_OK ? GIII_BOARD_CORES3
                                                                  : GIII_BOARD_CORES3_NO_CAMERA;
    }
    b->probed = true;
    return b->variant == GIII_BOARD_UNKNOWN ? GIII_ERR_UNAVAILABLE : GIII_OK;
}

static giii_feature_status_t from_dev(const giii_board_t *b, giii_hw_t h)
{
    switch (b->dev[h].status) {
    case GIII_DEV_OK:
    case GIII_DEV_INDIRECT:
        return GIII_FEATURE_SUPPORTED;
    case GIII_DEV_ABSENT:
        /* Absent on a unit whose base board was identified: the variant lacks it. */
        return b->variant == GIII_BOARD_UNKNOWN ? GIII_FEATURE_UNAVAILABLE
                                                : GIII_FEATURE_UNSUPPORTED;
    default:
        return GIII_FEATURE_UNAVAILABLE;
    }
}

giii_feature_status_t giii_board_feature(void *board, const char *f)
{
    const giii_board_t *b = board;
    static const struct {
        const char *name;
        int hw; /* -1: SoC feature, -2: never on this board */
    } MAP[] = {
        {"display", GIII_HW_PMIC},
        {"touch", GIII_HW_TOUCH},
        {"rtc", GIII_HW_RTC},
        {"imu.accel", GIII_HW_IMU},
        {"imu.gyro", GIII_HW_IMU},
        {"magnetometer", GIII_HW_MAG},
        {"light", GIII_HW_LIGHT},
        {"proximity", GIII_HW_LIGHT},
        {"camera", GIII_HW_CAMERA},
        {"speaker", GIII_HW_AMP},
        {"microphone", GIII_HW_ADC},
        {"battery", GIII_HW_PMIC},
        {"wifi", -1},
        {"ble", -1},
        {"usb.device", -1},
        {"usb.host", -1},
        {"sd", -1},
        {"port.a", -1},
        {"bluetooth.classic", -2},
        {"le.audio", -2},
        {"gps", -2},
        {"vibration", -2},
    };
    for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++) {
        if (strcmp(MAP[i].name, f) != 0) {
            continue;
        }
        if (MAP[i].hw == -2) {
            return GIII_FEATURE_UNSUPPORTED;
        }
        if (MAP[i].hw == -1) {
            return GIII_FEATURE_SUPPORTED; /* SoC / connector; runtime state is per service */
        }
        if (b == NULL || !b->probed) {
            return GIII_FEATURE_UNAVAILABLE;
        }
        return from_dev(b, (giii_hw_t)MAP[i].hw);
    }
    return GIII_FEATURE_UNSUPPORTED;
}
