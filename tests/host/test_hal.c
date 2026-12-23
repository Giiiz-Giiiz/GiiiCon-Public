#include "giii/hal/board.h"
#include "giii_test.h"

static giii_i2c_fake_t fake;
static giii_i2c_bus_t bus;
static giii_board_t board;

static void model_cores3(bool camera)
{
    giii_i2c_fake_init(&fake, &bus);
    giii_i2c_fake_add(&fake, 0x58)->regs[0x10] = 0x23; /* AW9523B */
    giii_i2c_fake_add(&fake, 0x34);                    /* AXP2101 */
    giii_i2c_fake_add(&fake, 0x38)->regs[0xA8] = 0x11; /* FT6336 vendor id */
    giii_i2c_fake_add(&fake, 0x51);                    /* BM8563 */
    giii_i2c_fake_add(&fake, 0x69)->regs[0x00] = 0x24; /* BMI270 */
    giii_i2c_fake_add(&fake, 0x23);                    /* LTR553 */
    if (camera) {
        giii_i2c_fake_add(&fake, 0x21)->regs[0x00] = 0x9B; /* GC0308 */
    }
    giii_i2c_fake_add(&fake, 0x36); /* AW88298 */
    giii_i2c_fake_add(&fake, 0x40); /* ES7210 */
}

static void test_bringup_sequence_and_variant(void)
{
    model_cores3(true);
    CHECK(giii_board_probe(&board, &bus) == GIII_OK);
    CHECK(board.variant == GIII_BOARD_CORES3);
    giii_i2c_fake_dev_t *aw = giii_i2c_fake_get(&fake, 0x58);
    CHECK(aw->regs[0x04] == 0x18 && aw->regs[0x05] == 0x0C && aw->regs[0x11] == 0x10);
    CHECK((aw->regs[0x03] & 0x83) == 0x83);               /* LCD out of reset, boost on */
    CHECK((aw->regs[0x02] & GIII_AW9523_P0_BUS_EN) == 0); /* 5V out stays off by default */
    giii_i2c_fake_dev_t *axp = giii_i2c_fake_get(&fake, 0x34);
    CHECK(axp->regs[0x90] == 0xBF && axp->regs[0x92] == 13 && axp->regs[0x95] == 28);
    CHECK(axp->regs[0x30] == 0x0F);
    for (int i = 0; i < GIII_HW_COUNT; i++) {
        uint8_t st = board.dev[i].status;
        CHECK(st == GIII_DEV_OK || (i == GIII_HW_MAG && st == GIII_DEV_INDIRECT));
    }
    CHECK(giii_board_feature(&board, "camera") == GIII_FEATURE_SUPPORTED);
    CHECK(giii_board_feature(&board, "magnetometer") == GIII_FEATURE_SUPPORTED); /* via aux */
    CHECK(giii_board_feature(&board, "bluetooth.classic") == GIII_FEATURE_UNSUPPORTED);
    CHECK(giii_board_feature(&board, "le.audio") == GIII_FEATURE_UNSUPPORTED);
    CHECK(giii_board_feature(&board, "teleporter") == GIII_FEATURE_UNSUPPORTED);
}

static void test_variant_without_camera(void)
{
    model_cores3(false);
    CHECK(giii_board_probe(&board, &bus) == GIII_OK);
    CHECK(board.variant == GIII_BOARD_CORES3_NO_CAMERA);
    CHECK(giii_board_feature(&board, "camera") == GIII_FEATURE_UNSUPPORTED);
    CHECK(giii_board_feature(&board, "touch") == GIII_FEATURE_SUPPORTED);
}

static void test_failing_and_unknown_board(void)
{
    model_cores3(true);
    giii_i2c_fake_get(&fake, 0x58)->regs[0x10] = 0x00; /* not an AW9523B */
    CHECK(giii_board_probe(&board, &bus) == GIII_ERR_UNAVAILABLE);
    CHECK(board.dev[GIII_HW_IOEXP].status == GIII_DEV_WRONG_ID);
    /* Nothing identified: missing devices are "unavailable", not claimed absent. */
    giii_i2c_fake_init(&fake, &bus);
    giii_board_probe(&board, &bus);
    CHECK(giii_board_feature(&board, "camera") == GIII_FEATURE_UNAVAILABLE);
    CHECK(giii_board_feature(NULL, "touch") == GIII_FEATURE_UNAVAILABLE);
}

static void test_stuck_device_cannot_hang_the_bus(void)
{
    model_cores3(true);
    giii_board_probe(&board, &bus);
    giii_i2c_dev_t *touch = &board.dev[GIII_HW_TOUCH];
    fake.recover_fixes_stuck = false;
    giii_i2c_fake_get(&fake, 0x38)->stuck = true;
    giii_touch_point_t p[2];
    for (int i = 0; i < 5; i++) {
        CHECK(giii_ft6336_read(touch, p, 2) == 0);
    }
    CHECK(touch->status == GIII_DEV_FAILED);
    CHECK(bus.recoveries == 3); /* stops hammering a dead device */
    uint32_t xfers = fake.xfers;
    giii_ft6336_read(touch, p, 2);
    CHECK(fake.xfers == xfers); /* fails fast without bus traffic */
    CHECK(giii_board_feature(&board, "touch") == GIII_FEATURE_UNAVAILABLE);
    /* Once recovered (e.g. its power domain cycled), the device can be re-armed. */
    giii_i2c_fake_get(&fake, 0x38)->stuck = false;
    giii_i2c_dev_reset(touch);
    CHECK(giii_ft6336_read(touch, p, 2) == 0 && touch->status == GIII_DEV_OK);
}

static void test_recovery_frees_bus_for_others(void)
{
    model_cores3(true);
    giii_board_probe(&board, &bus);
    giii_i2c_fake_get(&fake, 0x38)->stuck = true; /* recover() clears it */
    giii_touch_point_t p[2];
    giii_ft6336_read(&board.dev[GIII_HW_TOUCH], p, 2);
    giii_rtc_time_t t;
    bool valid;
    CHECK(giii_bm8563_get(&board.dev[GIII_HW_RTC], &t, &valid) == GIII_OK);
}

static void test_rtc(void)
{
    model_cores3(true);
    giii_board_probe(&board, &bus);
    giii_i2c_dev_t *rtc = &board.dev[GIII_HW_RTC];
    giii_i2c_fake_dev_t *f = giii_i2c_fake_get(&fake, 0x51);
    f->regs[0x02] = 0x80; /* VL set: oscillator stopped (battery removed) */
    giii_rtc_time_t t;
    bool valid = true;
    CHECK(giii_bm8563_get(rtc, &t, &valid) == GIII_OK && !valid);
    giii_rtc_time_t set = {
        .year = 2026, .month = 10, .day = 6, .weekday = 2, .hour = 23, .minute = 59, .second = 58};
    CHECK(giii_bm8563_set(rtc, &set) == GIII_OK);
    CHECK(f->regs[0x02] == 0x58 && f->regs[0x04] == 0x23 && f->regs[0x08] == 0x26);
    CHECK(giii_bm8563_get(rtc, &t, &valid) == GIII_OK && valid);
    CHECK(t.year == 2026 && t.month == 10 && t.day == 6 && t.hour == 23 && t.second == 58);
    set.year = 2105;
    giii_bm8563_set(rtc, &set);
    CHECK(giii_bm8563_get(rtc, &t, &valid) == GIII_OK && t.year == 2105);
    set.month = 13;
    CHECK(giii_bm8563_set(rtc, &set) == GIII_ERR_INVALID_ARG);
    f->regs[0x03] = 0x7A; /* minute 7A: not BCD */
    CHECK(giii_bm8563_get(rtc, &t, &valid) == GIII_OK && !valid);
    CHECK(giii_bm8563_alarm(rtc, 7, 30) == GIII_OK);
    CHECK(f->regs[0x09] == 0x30 && f->regs[0x0A] == 0x07 && (f->regs[0x01] & 0x02));
    f->regs[0x01] |= 0x08;
    bool fired;
    CHECK(giii_bm8563_alarm_fired(rtc, &fired, true) == GIII_OK && fired);
    CHECK((f->regs[0x01] & 0x08) == 0);
    CHECK(giii_bm8563_alarm(rtc, -1, 0) == GIII_OK && f->regs[0x09] == 0x80);
}

static void test_pmic(void)
{
    model_cores3(true);
    giii_board_probe(&board, &bus);
    giii_i2c_dev_t *pmic = &board.dev[GIII_HW_PMIC];
    giii_i2c_fake_dev_t *f = giii_i2c_fake_get(&fake, 0x34);
    f->regs[0x00] = 0x28; /* VBUS good + battery present */
    f->regs[0x01] = 0x20; /* charging */
    f->regs[0x34] = 0x0F;
    f->regs[0x35] = 0xA0; /* 4000 mV */
    f->regs[0x38] = 0x13;
    f->regs[0x39] = 0x88; /* 5000 mV */
    f->regs[0xA4] = 87;
    giii_power_status_t ps;
    CHECK(giii_axp2101_status(pmic, &ps) == GIII_OK);
    CHECK(ps.vbat_mv == 4000 && ps.vbus_mv == 5000 && ps.percent == 87 && ps.charge == 1);
    f->regs[0x00] = 0x00; /* no battery, no VBUS */
    CHECK(giii_axp2101_status(pmic, &ps) == GIII_OK && ps.percent == -1 && ps.vbus_mv == 0);
    CHECK(giii_axp2101_backlight(pmic, 255) == GIII_OK && f->regs[0x99] == 28 &&
          (f->regs[0x90] & 0x80));
    CHECK(giii_axp2101_backlight(pmic, 0) == GIII_OK && (f->regs[0x90] & 0x80) == 0);
    CHECK(giii_axp2101_set_ldo_mv(pmic, GIII_RAIL_CPUSLDO, 1000) == GIII_ERR_INVALID_ARG);
    CHECK(giii_axp2101_set_ldo_mv(pmic, GIII_RAIL_ALDO3, 3300) == GIII_OK && f->regs[0x94] == 28);

    giii_pek_t pek;
    f->regs[0x49] = 0x00;
    CHECK(giii_axp2101_pek_read(pmic, &pek) == GIII_OK && pek == GIII_PEK_NONE);
    f->regs[0x49] = 0x0B; /* short press + unrelated bits */
    CHECK(giii_axp2101_pek_read(pmic, &pek) == GIII_OK && pek == GIII_PEK_SHORT);
    CHECK(f->regs[0x49] == 0x08); /* only the key bits are written back (write-1-to-clear) */
    f->regs[0x49] = 0x04;
    CHECK(giii_axp2101_pek_read(pmic, &pek) == GIII_OK && pek == GIII_PEK_LONG);
}

static void test_touch_decode(void)
{
    model_cores3(true);
    giii_board_probe(&board, &bus);
    giii_i2c_fake_dev_t *f = giii_i2c_fake_get(&fake, 0x38);
    uint8_t frame[] = {0x02, 0x81, 0x3F, 0x10, 0xEF, 0, 0, 0x40, 0x0A, 0x20, 0x14, 0, 0};
    memcpy(&f->regs[0x02], frame, sizeof(frame));
    giii_touch_point_t p[2];
    CHECK(giii_ft6336_read(&board.dev[GIII_HW_TOUCH], p, 2) == 2);
    CHECK(p[0].x == 0x13F && p[0].y == 0x0EF && p[0].id == 1 && p[0].event == 2);
    CHECK(p[1].x == 0x00A && p[1].y == 0x014 && p[1].id == 2 && p[1].event == 1);
    f->regs[0x02] = 0x0F; /* garbage count during power-up */
    CHECK(giii_ft6336_read(&board.dev[GIII_HW_TOUCH], p, 2) == 0);
}

static void test_static_description(void)
{
    size_t n;
    const giii_pin_t *pins = giii_board_pins(&n);
    CHECK(n > 30);
    for (size_t i = 0; i < n; i++) {
        for (size_t k = i + 1; k < n; k++) {
            if (pins[i].gpio >= 0 && pins[i].gpio == pins[k].gpio) {
                fprintf(stderr, "gpio %d listed twice (%s, %s)\n", pins[i].gpio, pins[i].signal,
                        pins[k].signal);
                giii_test_failures++;
            }
        }
    }
    giii_board_conflicts(&n);
    CHECK(n >= 5);
}

int main(void)
{
    RUN(test_bringup_sequence_and_variant);
    RUN(test_variant_without_camera);
    RUN(test_failing_and_unknown_board);
    RUN(test_stuck_device_cannot_hang_the_bus);
    RUN(test_recovery_frees_bus_for_others);
    RUN(test_rtc);
    RUN(test_pmic);
    RUN(test_touch_decode);
    RUN(test_static_description);
    TEST_EXIT();
}
