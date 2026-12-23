/*
 * libFuzzer target: the USB management protocol (#20). Anything on the cable
 * can send bytes: the input is split into well-formed frames (so the command
 * handlers see arbitrary JSON, ids, offsets and lengths) followed by raw bytes
 * for the decoder. Prompts are answered from the input as well.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "giii/storage/memfs.h"
#include "giii/usb/server.h"

static giii_memfs_t sd_mem, sys_mem;
static giii_fs_t sd, sys;
static giii_pkgmgr_t pm;
static giii_usb_server_t srv;
static uint32_t token;
static bool asked;

static giii_err_t tx(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    (void)p;
    if (n > GIII_USBP_FRAME_MAX) {
        __builtin_trap();
    }
    return GIII_OK;
}

static void on_confirm(void *ctx, const giii_usb_confirm_t *c)
{
    (void)ctx;
    token = c->token;
    asked = true;
}

static bool any_runtime(void *ctx, const char *rt)
{
    (void)ctx;
    (void)rt;
    return true;
}

static void init(void)
{
    giii_memfs_init(&sd_mem, &sd, 4u << 20);
    giii_memfs_init(&sys_mem, &sys, 1u << 20);
    (void)giii_pkgmgr_init(&pm, &sd, &sys, "/data/dev.giiicon.os/pkgdb");
    pm.runtime_available = any_runtime;
    (void)giii_pkgmgr_reconcile(&pm, NULL);
    giii_usb_server_config_t cfg = {
        .pm = &pm, .write = tx, .confirm = on_confirm, .max_payload = 1024, .max_upload = 65536};
    (void)giii_usb_server_init(&srv, &cfg);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static bool ready;
    if (!ready) {
        init();
        ready = true;
    }
    giii_usb_server_disconnect(&srv);
    int64_t now = 0;
    uint8_t frame[GIII_USBP_FRAME_MAX];
    size_t i = 0;
    /* records: kind, cmd, len (1 byte, x8), answer byte, payload */
    while (i + 4 <= size) {
        uint8_t kind = (uint8_t)(1 + data[i] % 4);
        uint16_t cmd = data[i + 1];
        size_t len = (size_t)data[i + 2] * 8;
        uint8_t ans = data[i + 3];
        i += 4;
        if (len > size - i) {
            len = size - i;
        }
        if (kind == GIII_USBP_DATA) {
            cmd = (uint16_t)(1 + cmd % 4); /* hit live transfer ids */
        }
        size_t n = giii_usbp_encode(frame, sizeof(frame), kind, (uint16_t)i, cmd, data + i, len);
        giii_usb_server_feed(&srv, frame, n, now);
        i += len;
        if (asked) {
            asked = false;
            (void)giii_usb_answer(&srv, token, ans & 1);
        }
        now += (int64_t)(ans >> 1) * 500000;
        giii_usb_server_tick(&srv, now);
    }
    giii_usb_server_feed(&srv, data + i, size - i, now);
    return 0;
}
