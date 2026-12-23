#include "giii/hal/sd.h"
#include "giii_test.h"
#include <string.h>

typedef struct {
    giii_err_t mount, unmount, expose, withdraw, format;
    bool ro, local, pc;
    unsigned invalid, formats;
} fake_t;
static giii_err_t mount(void *ctx, bool *ro)
{
    fake_t *f = ctx;
    CHECK(!f->pc);
    *ro = f->ro;
    f->local = f->mount == GIII_OK;
    return f->mount;
}
static giii_err_t unmount(void *ctx)
{
    fake_t *f = ctx;
    if (f->unmount == GIII_OK)
        f->local = false;
    return f->unmount;
}
static giii_err_t expose(void *ctx, bool on)
{
    fake_t *f = ctx;
    giii_err_t err = on ? f->expose : f->withdraw;
    if (on)
        CHECK(!f->local);
    if (err == GIII_OK)
        f->pc = on;
    return err;
}
static void invalid(void *ctx)
{
    ((fake_t *)ctx)->invalid++;
}
static giii_err_t format(void *ctx)
{
    fake_t *f = ctx;
    CHECK(!f->local && !f->pc); /* only a detached card is erased */
    if (f->format == GIII_OK) {
        f->formats++;
        f->mount = GIII_OK; /* the new file system mounts */
    }
    return f->format;
}
static void test_sd(void)
{
    fake_t f = {0};
    giii_sd_t sd;
    giii_sd_ops_t ops = {
        .mount = mount, .unmount = unmount, .expose = expose, .invalidate = invalid, .ctx = &f};
    giii_sd_init(&sd, &ops);
    CHECK(giii_sd_access(&sd, false) == GIII_ERR_UNAVAILABLE);
    f.mount = GIII_ERR_UNAVAILABLE;
    CHECK((giii_sd_mount(&sd)) == (GIII_ERR_UNAVAILABLE));
    f.mount = GIII_ERR_CORRUPT;
    CHECK((giii_sd_mount(&sd)) == (GIII_ERR_CORRUPT));
    CHECK((sd.state) == (GIII_SD_FAILED));
    f.mount = GIII_OK;
    f.ro = true;
    CHECK((giii_sd_mount(&sd)) == (GIII_OK));
    CHECK(giii_sd_access(&sd, true) == GIII_ERR_DENIED);
    CHECK(giii_sd_access(&sd, false) == GIII_OK);
    CHECK((giii_sd_export(&sd)) == (GIII_OK));
    CHECK((f.invalid) == (1));
    CHECK(giii_sd_access(&sd, false) == GIII_ERR_BUSY);
    CHECK((giii_sd_mount(&sd)) == (GIII_ERR_BUSY));
    f.withdraw = GIII_ERR_IO;
    CHECK((giii_sd_finish(&sd)) == (GIII_ERR_IO));
    CHECK(f.pc);
    CHECK(!f.local);
    f.withdraw = GIII_OK;
    CHECK((giii_sd_finish(&sd)) == (GIII_OK));
    CHECK(!f.pc);
    CHECK(f.local);
    f.expose = GIII_ERR_IO;
    CHECK((giii_sd_export(&sd)) == (GIII_ERR_IO));
    CHECK(f.local);
    CHECK(!f.pc);
    f.unmount = GIII_ERR_IO;
    CHECK((giii_sd_export(&sd)) == (GIII_ERR_IO));
    CHECK(!f.pc);
    CHECK(giii_sd_fault(&sd, GIII_ERR_UNAVAILABLE) == GIII_ERR_IO);
    CHECK(f.local);
    f.unmount = GIII_OK;
    CHECK(giii_sd_fault(&sd, GIII_ERR_UNAVAILABLE) == GIII_OK);
    CHECK((sd.state) == (GIII_SD_ABSENT));
    CHECK(giii_sd_access(&sd, false) == GIII_ERR_UNAVAILABLE);
    f.ro = false;
    f.expose = GIII_OK;
    CHECK((giii_sd_mount(&sd)) == (GIII_OK));
    CHECK(giii_sd_access(&sd, true) == GIII_OK);
    CHECK((giii_sd_export(&sd)) == (GIII_OK));
    giii_sd_fault(&sd, GIII_ERR_IO);
    CHECK(!f.pc);
    CHECK(!f.local);
    CHECK((sd.state) == (GIII_SD_FAILED));
}
static void test_sd_format(void)
{
    fake_t f = {0};
    giii_sd_t sd;
    giii_sd_ops_t ops = {.mount = mount,
                         .unmount = unmount,
                         .expose = expose,
                         .invalidate = invalid,
                         .format = format,
                         .ctx = &f};
    giii_sd_init(&sd, &ops);
    /* an unreadable card can be formatted and then mounts */
    f.mount = GIII_ERR_CORRUPT;
    CHECK(giii_sd_mount(&sd) == GIII_ERR_CORRUPT);
    CHECK(giii_sd_format(&sd) == GIII_OK);
    CHECK(f.formats == 1 && sd.state == GIII_SD_MOUNTED && f.local);
    /* mounted: apps lose their descriptors first */
    unsigned before = f.invalid;
    uint32_t epoch = sd.epoch;
    CHECK(giii_sd_format(&sd) == GIII_OK);
    CHECK(f.invalid == before + 1 && f.formats == 2 && sd.epoch > epoch);
    /* the PC owns it: refused, untouched */
    CHECK(giii_sd_export(&sd) == GIII_OK);
    CHECK(giii_sd_format(&sd) == GIII_ERR_BUSY && f.formats == 2);
    CHECK(giii_sd_finish(&sd) == GIII_OK);
    /* write-protected: refused */
    f.ro = true;
    CHECK(giii_sd_fault(&sd, GIII_ERR_UNAVAILABLE) == GIII_OK); /* reinserted */
    CHECK(giii_sd_mount(&sd) == GIII_OK);
    CHECK(giii_sd_format(&sd) == GIII_ERR_DENIED && f.formats == 2);
    f.ro = false;
    CHECK(giii_sd_fault(&sd, GIII_ERR_UNAVAILABLE) == GIII_OK);
    CHECK(giii_sd_mount(&sd) == GIII_OK);
    /* a refused detach keeps the card for an explicit retry, nothing erased */
    f.unmount = GIII_ERR_BUSY;
    CHECK(giii_sd_format(&sd) == GIII_ERR_BUSY && f.formats == 2);
    CHECK(sd.state == GIII_SD_FAILED);
    f.unmount = GIII_OK;
    /* no card: nothing written, stays absent */
    f.format = GIII_ERR_UNAVAILABLE;
    f.mount = GIII_ERR_UNAVAILABLE;
    CHECK(giii_sd_format(&sd) == GIII_ERR_UNAVAILABLE && sd.state == GIII_SD_ABSENT);
    /* a write failure part way leaves it failed */
    f.format = GIII_ERR_IO;
    CHECK(giii_sd_format(&sd) == GIII_ERR_IO && sd.state == GIII_SD_FAILED);
    /* no backend: unsupported */
    ops.format = NULL;
    giii_sd_init(&sd, &ops);
    CHECK(giii_sd_format(&sd) == GIII_ERR_UNSUPPORTED);
}
int main(void)
{
    RUN(test_sd);
    RUN(test_sd_format);
    TEST_EXIT();
}
