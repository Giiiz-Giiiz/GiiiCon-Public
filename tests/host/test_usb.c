#include "giii/crypto.h"
#include "giii/json.h"
#include "giii/storage/path.h"
#include "giii/usb/msc.h"
#include "giii/usb/server.h"
#include "giii_test.h"
#include "pkg_helpers.h"

/* --- framing ------------------------------------------------------------------------------ */

typedef struct {
    int frames;
    giii_usbp_frame_t last;
    uint8_t payload[GIII_USBP_MAX_PAYLOAD];
    size_t noise;
} sink_t;

static void sink_frame(void *ctx, const giii_usbp_frame_t *f)
{
    sink_t *s = ctx;
    s->frames++;
    s->last = *f;
    memcpy(s->payload, f->payload, f->len);
}

static void sink_noise(void *ctx, const uint8_t *p, size_t n)
{
    (void)p;
    ((sink_t *)ctx)->noise += n;
}

static void test_framing(void)
{
    static giii_usbp_dec_t d;
    static sink_t s;
    memset(&s, 0, sizeof(s));
    giii_usbp_dec_init(&d, 1024, sink_frame, sink_noise, &s);
    uint8_t f[64];
    size_t n = giii_usbp_encode(f, sizeof(f), GIII_USBP_REQ, 7, 0x10, "{}", 2);
    CHECK(n == GIII_USBP_HDR + 2 + GIII_USBP_TRAILER);
    CHECK(giii_usbp_encode(f, 10, GIII_USBP_REQ, 7, 0x10, "{}", 2) == 0);

    /* Log text around it, with a false start (SOF + garbage) right before the frame. */
    const char *log = "I (123) boot: hello\r\n";
    giii_usbp_dec_feed(&d, (const uint8_t *)log, strlen(log));
    uint8_t fake[] = {GIII_USBP_SOF0, GIII_USBP_SOF1, 1, 1, 0, 0, 0, 0, 0xff, 0x0f, 0, 0};
    giii_usbp_dec_feed(&d, fake, sizeof(fake));
    giii_usbp_dec_feed(&d, f, n);
    CHECK(s.frames == 1 && s.last.id == 7 && s.last.cmd == 0x10 && s.last.len == 2);
    CHECK(memcmp(s.payload, "{}", 2) == 0);
    CHECK(d.bad_header == 1 && s.noise == strlen(log) + sizeof(fake));

    /* Byte by byte, then a payload with a flipped bit, then a good frame. */
    for (size_t i = 0; i < n; i++) {
        giii_usbp_dec_feed(&d, f + i, 1);
    }
    CHECK(s.frames == 2);
    uint8_t bad[64];
    memcpy(bad, f, n);
    bad[GIII_USBP_HDR] ^= 0x01;
    giii_usbp_dec_feed(&d, bad, n);
    giii_usbp_dec_feed(&d, f, n);
    CHECK(s.frames == 3 && d.bad_crc == 1);

    /* Longer than allowed: rejected without waiting for 4 KB. */
    uint8_t big[GIII_USBP_FRAME_MAX];
    static uint8_t zeros[2000];
    size_t bn = giii_usbp_encode(big, sizeof(big), GIII_USBP_DATA, 1, 1, zeros, sizeof(zeros));
    giii_usbp_dec_feed(&d, big, GIII_USBP_HDR);
    CHECK(d.too_long == 1 && d.have < GIII_USBP_HDR);
    giii_usbp_dec_feed(&d, big + GIII_USBP_HDR, bn - GIII_USBP_HDR);
    giii_usbp_dec_feed(&d, f, n);
    CHECK(s.frames == 4);

    /* Garbage storm: never crashes, never invents a frame. */
    uint32_t x = 12345;
    uint8_t junk[4096];
    for (int round = 0; round < 64; round++) {
        for (size_t i = 0; i < sizeof(junk); i++) {
            x = x * 1103515245u + 12345u;
            junk[i] = (x >> 24) % 3 == 0   ? GIII_USBP_SOF0
                      : (x >> 24) % 3 == 1 ? GIII_USBP_SOF1
                                           : (uint8_t)(x >> 16);
        }
        giii_usbp_dec_feed(&d, junk, sizeof(junk));
    }
    giii_usbp_dec_reset(&d);
    giii_usbp_dec_feed(&d, f, n);
    CHECK(s.frames == 5);
    /* Same CRCs as Python's binascii.crc_hqx(.., 0xffff) and zlib.crc32. */
    CHECK(giii_usbp_crc16((const uint8_t *)"123456789", 9) == 0x29B1);
    CHECK(giii_usbp_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u);
}

/* --- server harness ----------------------------------------------------------------------- */

static giii_memfs_t sd_mem, sys_mem;
static giii_fs_t sd, sys;
static giii_pkgmgr_t pm;
static giii_usb_server_t srv;
static int64_t now;

typedef struct {
    bool have;
    uint16_t cmd;
    char text[GIII_USBP_MAX_PAYLOAD + 1];
} resp_t;

static struct {
    giii_usbp_dec_t dec;
    resp_t resp[64];
    int evt[256];
    char last_evt[512];
    uint8_t data[GIII_USBP_MAX_PAYLOAD];
    size_t data_len;
    uint16_t data_id;
    uint16_t next_id;
    int confirms;
    giii_usb_confirm_t last_confirm;
    int withdrawn;
    bool busy;
    int runs;
    uint8_t link;
    int installs;
    bool last_native_ok;
    char last_installed[65];
} cl;

static void cl_frame(void *ctx, const giii_usbp_frame_t *f)
{
    (void)ctx;
    if (f->kind == GIII_USBP_RESP) {
        resp_t *r = &cl.resp[f->id % 64];
        r->have = true;
        r->cmd = f->cmd;
        memcpy(r->text, f->payload, f->len);
        r->text[f->len] = '\0';
    } else if (f->kind == GIII_USBP_EVT) {
        cl.evt[f->cmd & 0xff]++;
        size_t n = f->len < sizeof(cl.last_evt) - 1 ? f->len : sizeof(cl.last_evt) - 1;
        memcpy(cl.last_evt, f->payload, n);
        cl.last_evt[n] = '\0';
    } else if (f->kind == GIII_USBP_DATA) {
        memcpy(cl.data, f->payload, f->len);
        cl.data_len = f->len;
        cl.data_id = f->id;
    }
}

static giii_err_t tx(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    giii_usbp_dec_feed(&cl.dec, p, n);
    return GIII_OK;
}

static void on_confirm(void *ctx, const giii_usb_confirm_t *c)
{
    (void)ctx;
    cl.confirms++;
    cl.last_confirm = *c;
}

static void on_withdrawn(void *ctx, uint32_t token)
{
    (void)ctx;
    (void)token;
    cl.withdrawn++;
}

static bool vol_busy(void *ctx, char *why, size_t n)
{
    (void)ctx;
    if (cl.busy) {
        (void)snprintf(why, n, "SD exported to the PC");
    }
    return cl.busy;
}

static giii_err_t do_run(void *ctx, const char *id, char *why, size_t n)
{
    (void)ctx;
    (void)id;
    (void)why;
    (void)n;
    cl.runs++;
    return GIII_OK;
}

static void on_installed(void *ctx, const giii_manifest_t *mf, bool native_ok)
{
    (void)ctx;
    cl.installs++;
    cl.last_native_ok = native_ok;
    (void)snprintf(cl.last_installed, sizeof(cl.last_installed), "%s", mf->id);
}

static void on_state(void *ctx, uint8_t link, const char *op)
{
    (void)ctx;
    (void)op;
    cl.link = link;
}

static giii_feature_status_t features(void *ctx, const char *f)
{
    (void)ctx;
    (void)f;
    return GIII_FEATURE_SUPPORTED;
}

static bool runtimes(void *ctx, const char *rt)
{
    (void)ctx;
    return strcmp(rt, "native-builtin") == 0 || strcmp(rt, "native-elf") == 0;
}

static void setup(void)
{
    giii_usb_server_deinit(&srv);
    giii_pkgmgr_deinit(&pm);
    giii_memfs_free(&sd_mem);
    giii_memfs_free(&sys_mem);
    giii_memfs_init(&sd_mem, &sd, 8u << 20);
    giii_memfs_init(&sys_mem, &sys, 1u << 20);
    memset(&pm, 0, sizeof(pm));
    CHECK(giii_pkgmgr_init(&pm, &sd, &sys, "/data/dev.giiicon.os/pkgdb") == GIII_OK);
    pm.feature_query = features;
    pm.runtime_available = runtimes;
    CHECK(giii_pkgmgr_reconcile(&pm, NULL) == GIII_OK);
    memset(&cl, 0, sizeof(cl));
    giii_usbp_dec_init(&cl.dec, 0, cl_frame, NULL, NULL);
    giii_usb_server_config_t cfg = {.pm = &pm,
                                    .write = tx,
                                    .confirm = on_confirm,
                                    .confirm_withdrawn = on_withdrawn,
                                    .run = do_run,
                                    .volume_busy = vol_busy,
                                    .state = on_state,
                                    .installed = on_installed,
                                    .max_payload = 1024};
    CHECK(giii_usb_server_init(&srv, &cfg) == GIII_OK);
    now = 1000000;
}

static uint16_t req_id(uint16_t id, uint16_t cmd, const char *json)
{
    uint8_t f[GIII_USBP_FRAME_MAX];
    size_t n = giii_usbp_encode(f, sizeof(f), GIII_USBP_REQ, id, cmd, json, strlen(json));
    cl.resp[id % 64].have = false;
    giii_usb_server_feed(&srv, f, n, now);
    return id;
}

static uint16_t req(uint16_t cmd, const char *json)
{
    return req_id(++cl.next_id, cmd, json);
}

static const char *resp(uint16_t id)
{
    return cl.resp[id % 64].have ? cl.resp[id % 64].text : "";
}

static void approve(bool yes)
{
    CHECK(giii_usb_answer(&srv, cl.last_confirm.token, yes) == GIII_OK);
}

static void hello_and_pair(void)
{
    CHECK_CONTAINS(resp(req(GIII_USBC_HELLO, "{\"proto\":[1,1],\"max_payload\":4096}")),
                   "\"ok\":true");
    uint16_t p = req(GIII_USBC_PAIR, "{\"host\":\"test-pc\"}");
    approve(true);
    CHECK_CONTAINS(resp(p), "\"ok\":true");
}

static long file_bytes(const char *name, uint8_t **out)
{
    char path[256];
    (void)snprintf(path, sizeof(path), "%s/packages/%s", GIII_FIXTURES, name);
    return read_host_file(path, out);
}

static void hexs(const uint8_t *b, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) {
        (void)snprintf(out + i * 2, 3, "%02x", b[i]);
    }
}

/* Uploads a blob in `chunk`-byte DATA frames; returns the xfer id (0 on failure). */
static uint32_t upload(const uint8_t *blob, size_t len, size_t chunk, bool wrong_sha)
{
    uint8_t sha[32];
    giii_sha256(blob, len, sha);
    if (wrong_sha) {
        sha[0] ^= 1;
    }
    char hex[65];
    hexs(sha, 32, hex);
    char json[160];
    (void)snprintf(json, sizeof(json), "{\"size\":%zu,\"sha256\":\"%s\"}", len, hex);
    const char *r = resp(req(GIII_USBC_UPLOAD, json));
    const char *x = strstr(r, "\"xfer\":");
    if (x == NULL) {
        fprintf(stderr, "  upload refused: %s\n", r);
        return 0;
    }
    uint32_t xfer = (uint32_t)atoi(x + 7);
    for (size_t off = 0; off < len; off += chunk) {
        size_t n = len - off < chunk ? len - off : chunk;
        uint8_t p[4 + 2048];
        giii_usbp_put32(p, (uint32_t)off);
        memcpy(p + 4, blob + off, n);
        uint8_t f[GIII_USBP_FRAME_MAX];
        size_t fn =
            giii_usbp_encode(f, sizeof(f), GIII_USBP_DATA, ++cl.next_id, (uint16_t)xfer, p, 4 + n);
        giii_usb_server_feed(&srv, f, fn, now);
    }
    return xfer;
}

/* --- server tests ------------------------------------------------------------------------- */

static void escaped_devinfo(void *ctx, giii_usb_devinfo_t *out)
{
    (void)ctx;
    memset(out->name, 1, sizeof(out->name) - 1);
    memset(out->os_version, 1, sizeof(out->os_version) - 1);
    memset(out->board, 1, sizeof(out->board) - 1);
    memset(out->update, 1, sizeof(out->update) - 1);
    out->sdk = 0x000201;
}

static void test_info_fits_negotiated_payload(void)
{
    setup();
    srv.cfg.devinfo = escaped_devinfo;
    hello_and_pair();
    srv.max_payload = 2048;
    const char *text = resp(req(GIII_USBC_INFO, ""));
    CHECK(strlen(text) <= srv.max_payload);
    CHECK_CONTAINS(text, "\\u0001");
    CHECK_CONTAINS(text, "\"sdk_feature_revisions\":");
    giii_json_tok_t tokens[128];
    giii_json_t json;
    CHECK(giii_json_parse(&json, text, strlen(text), tokens, 128, 8) == GIII_OK);

    srv.max_payload = 512;
    giii_usbp_dec_set_max(&cl.dec, 512);
    text = resp(req(GIII_USBC_INFO, ""));
    CHECK(strlen(text) <= 512);
    CHECK_CONTAINS(text, "\"compact\":true");
    CHECK_CONTAINS(text, "\"sdk\":513");
    CHECK_CONTAINS(text, "\"mic\":1");
    CHECK(giii_json_parse(&json, text, strlen(text), tokens, 128, 8) == GIII_OK);
}

static void test_trust_ladder(void)
{
    setup();
    CHECK_CONTAINS(resp(req(GIII_USBC_LIST, "")), "say HELLO first");
    CHECK_CONTAINS(resp(req(GIII_USBC_HELLO, "{\"proto\":[2,3]}")), "GIII_ERR_INCOMPATIBLE");
    CHECK_CONTAINS(resp(req(GIII_USBC_HELLO, "{\"proto\":[1,4],\"max_payload\":100}")),
                   "\"max_payload\":512"); /* clamped up to the minimum */
    CHECK(giii_usb_server_link(&srv) == GIII_USB_LINK_HELLO && cl.link == GIII_USB_LINK_HELLO);
    const char *info = resp(req(GIII_USBC_INFO, ""));
    CHECK_CONTAINS(info, "\"link\":\"hello\"");
    CHECK(strstr(info, "free") == NULL); /* nothing about storage before pairing */
    CHECK_CONTAINS(resp(req(GIII_USBC_LIST, "")), "not paired");
    CHECK_CONTAINS(resp(req(GIII_USBC_UPLOAD, "{}")), "not paired");

    uint16_t p = req(GIII_USBC_PAIR, "{\"host\":\"test-pc\"}");
    CHECK(cl.confirms == 1 && cl.last_confirm.ask == GIII_USB_ASK_PAIR);
    CHECK_CONTAINS(cl.last_confirm.subject, "test-pc");
    CHECK(cl.evt[GIII_USBE_PENDING] == 1 && strcmp(resp(p), "") == 0);
    /* a retry of the same request while the prompt is open: no second prompt */
    req_id(p, GIII_USBC_PAIR, "{}");
    CHECK(cl.confirms == 1 && cl.evt[GIII_USBE_PENDING] == 2);
    approve(false);
    CHECK_CONTAINS(resp(p), "declined on the device");
    CHECK(giii_usb_answer(&srv, cl.last_confirm.token, true) == GIII_ERR_STALE_HANDLE);
    p = req(GIII_USBC_PAIR, "{}");
    approve(true);
    CHECK_CONTAINS(resp(p), "\"ok\":true");
    CHECK_CONTAINS(resp(req(GIII_USBC_INFO, "")), "\"free\":");
    CHECK_CONTAINS(resp(req(GIII_USBC_LIST, "")), "\"packages\":[]");
    CHECK_CONTAINS(resp(req(GIII_USBC_LOGS, "{\"on\":true}")), "developer session");

    /* Unplugging ends the pairing. */
    giii_usb_server_disconnect(&srv);
    CHECK(cl.link == GIII_USB_LINK_CHARGE);
    CHECK_CONTAINS(resp(req(GIII_USBC_INFO, "")), "say HELLO first");
    /* A new companion (HELLO) must pair again, too. */
    hello_and_pair();
    CHECK_CONTAINS(resp(req(GIII_USBC_HELLO, "{}")), "\"ok\":true");
    CHECK_CONTAINS(resp(req(GIII_USBC_LIST, "")), "not paired");
    CHECK_CONTAINS(resp(req(0x7e, "")), "not paired");
    hello_and_pair();
    CHECK_CONTAINS(resp(req(0x7e, "")), "unknown command");
    CHECK_CONTAINS(resp(req(GIII_USBC_LIST, "[1,2]")), "not a JSON object");
}

static void test_upload_and_install(void)
{
    setup();
    hello_and_pair();
    uint8_t *blob;
    long n = file_bytes("hello-unsigned.giii", &blob);
    CHECK(n > 0);

    /* Wrong hash: discarded at the last chunk. */
    upload(blob, (size_t)n, 200, true);
    CHECK_CONTAINS(resp(cl.next_id), "does not match");

    /* Lost chunk, repeated chunk and a chunk from the future all just report "next". */
    char hex[65];
    uint8_t sha[32];
    giii_sha256(blob, (size_t)n, sha);
    hexs(sha, 32, hex);
    char json[160];
    (void)snprintf(json, sizeof(json), "{\"size\":%ld,\"sha256\":\"%s\"}", n, hex);
    const char *r = resp(req(GIII_USBC_UPLOAD, json));
    CHECK_CONTAINS(r, "\"chunk\":1020");
    uint32_t xfer = (uint32_t)atoi(strstr(r, "\"xfer\":") + 7);
    uint8_t p[4 + 400];
    uint8_t f[GIII_USBP_FRAME_MAX];
    struct {
        uint32_t off, len;
        const char *want;
    } steps[] = {{0, 300, "\"next\":300"},
                 {500, 100, "\"next\":300"},
                 {0, 300, "\"next\":300"},
                 {300, 300, "\"next\":600"},
                 {600, (uint32_t)n - 600, "\"done\":true"}};
    for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        giii_usbp_put32(p, steps[i].off);
        memcpy(p + 4, blob + steps[i].off, steps[i].len);
        size_t fn = giii_usbp_encode(f, sizeof(f), GIII_USBP_DATA, ++cl.next_id, (uint16_t)xfer, p,
                                     4 + steps[i].len);
        giii_usb_server_feed(&srv, f, fn, now);
        CHECK_CONTAINS(resp(cl.next_id), steps[i].want);
    }
    free(blob);

    /* Unsigned app: the owner sees that it is unsigned. */
    char ins[64];
    (void)snprintf(ins, sizeof(ins), "{\"xfer\":%u}", (unsigned)xfer);
    uint16_t id = req(GIII_USBC_INSTALL, ins);
    CHECK(cl.last_confirm.ask == GIII_USB_ASK_INSTALL_UNSIGNED);
    CHECK_CONTAINS(cl.last_confirm.subject, "dev.giiicon.tests.hello");
    CHECK_CONTAINS(cl.last_confirm.detail, "unsigned");
    approve(true);
    CHECK_CONTAINS(resp(id), "\"version\":\"0.1.0\"");
    CHECK(giii_pkgmgr_find(&pm, "dev.giiicon.tests.hello") != NULL);
    /* The companion did not see the answer and retries: same answer, nothing runs twice. */
    int confirms = cl.confirms;
    req_id(id, GIII_USBC_INSTALL, ins);
    CHECK_CONTAINS(resp(id), "\"version\":\"0.1.0\"");
    CHECK(cl.confirms == confirms);
    CHECK_CONTAINS(resp(req(GIII_USBC_INSTALL, ins)), "no such upload"); /* used up */

    /* A signed update asks as a normal install. */
    n = file_bytes("hello-v2-signed.giii", &blob);
    xfer = upload(blob, (size_t)n, 1000, false);
    free(blob);
    (void)snprintf(ins, sizeof(ins), "{\"xfer\":%u}", (unsigned)xfer);
    id = req(GIII_USBC_INSTALL, ins);
    CHECK(cl.last_confirm.ask == GIII_USB_ASK_INSTALL);
    CHECK_CONTAINS(cl.last_confirm.detail, "signed ed25519:");
    approve(true);
    /* A local (unsigned) build of this id cannot replace another publisher's signed one. */
    CHECK_CONTAINS(resp(id), "\"ok\":false");
    CHECK_CONTAINS(resp(id), "GIII_ERR_DENIED");

    CHECK_CONTAINS(resp(req(GIII_USBC_LIST, "")), "\"id\":\"dev.giiicon.tests.hello\"");
    CHECK_CONTAINS(resp(req(GIII_USBC_RUN, "{\"id\":\"dev.giiicon.tests.hello\"}")), "\"ok\":true");
    CHECK(cl.runs == 1);
    CHECK_CONTAINS(resp(req(GIII_USBC_RUN, "{\"id\":\"nope\"}")), "no such package");

    /* Uninstall asks; declining keeps it. */
    id = req(GIII_USBC_UNINSTALL, "{\"id\":\"dev.giiicon.tests.hello\"}");
    CHECK(cl.last_confirm.ask == GIII_USB_ASK_UNINSTALL);
    approve(false);
    CHECK(giii_pkgmgr_find(&pm, "dev.giiicon.tests.hello") != NULL);
    /* The SD goes to the PC while the prompt is up: approving then does nothing. */
    id = req(GIII_USBC_UNINSTALL, "{\"id\":\"dev.giiicon.tests.hello\"}");
    cl.busy = true;
    approve(true);
    cl.busy = false;
    CHECK_CONTAINS(resp(id), "GIII_ERR_BUSY");
    CHECK(giii_pkgmgr_find(&pm, "dev.giiicon.tests.hello") != NULL);
    id = req(GIII_USBC_UNINSTALL, "{\"id\":\"dev.giiicon.tests.hello\"}");
    approve(true);
    CHECK_CONTAINS(resp(id), "\"ok\":true");
    CHECK(giii_pkgmgr_find(&pm, "dev.giiicon.tests.hello") == NULL);
}

static void test_dev_session_and_native(void)
{
    setup();
    hello_and_pair();
    CHECK_CONTAINS(resp(req(GIII_USBC_DEV, "{\"minutes\":90}")), "minutes: 1..60");
    uint16_t id = req(GIII_USBC_DEV, "{\"minutes\":5}");
    CHECK(cl.last_confirm.ask == GIII_USB_ASK_DEV);
    approve(true);
    CHECK_CONTAINS(resp(id), "\"ok\":true");
    CHECK(cl.link == GIII_USB_LINK_DEV);

    /* Unsigned VM-level app: no prompt in a developer session. */
    uint8_t *blob;
    long n = file_bytes("hello-unsigned.giii", &blob);
    uint32_t xfer = upload(blob, (size_t)n, 1000, false);
    free(blob);
    char ins[64];
    (void)snprintf(ins, sizeof(ins), "{\"xfer\":%u}", (unsigned)xfer);
    int before = cl.confirms;
    CHECK_CONTAINS(resp(req(GIII_USBC_INSTALL, ins)), "\"ok\":true");
    CHECK(cl.confirms == before);
    CHECK(cl.installs >= 1 && !cl.last_native_ok); /* no Native Trust for VM code */

    /* Native code still asks, with its own prompt kind. */
    n = file_bytes("native-signed.giii", &blob);
    xfer = upload(blob, (size_t)n, 1000, false);
    (void)snprintf(ins, sizeof(ins), "{\"xfer\":%u}", (unsigned)xfer);
    id = req(GIII_USBC_INSTALL, ins);
    CHECK(cl.confirms == before + 1 && cl.last_confirm.ask == GIII_USB_ASK_INSTALL_NATIVE);
    approve(true);
    CHECK_CONTAINS(resp(id), "\"ok\":true");
    /* the approval is passed on, so the firmware records Native Trust for this package */
    CHECK(cl.last_native_ok && strcmp(cl.last_installed, "dev.giiicon.tests.native") == 0);

    /* A session opened with native trust skips that prompt too. */
    id = req(GIII_USBC_DEV, "{\"minutes\":5,\"native\":true}");
    CHECK(cl.last_confirm.ask == GIII_USB_ASK_DEV_NATIVE);
    approve(true);
    CHECK_CONTAINS(resp(req(GIII_USBC_UNINSTALL, "{\"id\":\"dev.giiicon.tests.native\"}")),
                   "\"ok\":true");
    xfer = upload(blob, (size_t)n, 1000, false);
    free(blob);
    (void)snprintf(ins, sizeof(ins), "{\"xfer\":%u}", (unsigned)xfer);
    before = cl.confirms;
    CHECK_CONTAINS(resp(req(GIII_USBC_INSTALL, ins)), "\"ok\":true");
    CHECK(cl.confirms == before);

    /* Logs only flow in a developer session, framed. */
    CHECK_CONTAINS(resp(req(GIII_USBC_LOGS, "{\"on\":true}")), "\"ok\":true");
    giii_usb_server_log(&srv, 'I', "giiicon", "boot \"ok\"\n", 42);
    giii_usb_server_tick(&srv, now);
    CHECK(cl.evt[GIII_USBE_LOG] == 1);
    CHECK_CONTAINS(cl.last_evt, "\"msg\":\"boot \\\"ok\\\"\\u000a\"");
    for (int i = 0; i < 200; i++) {
        giii_usb_server_log(&srv, 'W', "spam", "0123456789012345678901234567890123456789", i);
    }
    for (int i = 0; i < 100; i++) {
        giii_usb_server_tick(&srv, now);
    }
    CHECK(cl.evt[GIII_USBE_LOG_LOST] >= 1);

    /* The session expires on its own. */
    now += 6LL * 60 * 1000000;
    giii_usb_server_tick(&srv, now);
    CHECK(cl.link == GIII_USB_LINK_PAIRED);
    int logs = cl.evt[GIII_USBE_LOG];
    giii_usb_server_log(&srv, 'I', "giiicon", "after", 1);
    giii_usb_server_tick(&srv, now);
    CHECK(cl.evt[GIII_USBE_LOG] == logs);
}

static int find_hex(const char *r, const char *key, char out[65])
{
    const char *p = strstr(r, key);
    if (p == NULL) {
        return -1;
    }
    p += strlen(key);
    memcpy(out, p, 64);
    out[64] = '\0';
    return 0;
}

static void test_backup_restore(void)
{
    setup();
    hello_and_pair();
    giii_install_result_t res;
    giii_install_opts_t opts = {.origin = GIII_ORIGIN_LOCAL};
    CHECK(load_fixture(&sd, "hello-signed.giii", "/usb/a.giii") > 0);
    CHECK(giii_pkgmgr_install(&pm, "/usb/a.giii", &opts, &res) == GIII_OK);
    char path[160];
    CHECK(giii_path_build(GIII_AREA_DATA, "dev.giiicon.tests.hello", "save.txt", path,
                          sizeof(path)) == GIII_OK);
    put_bytes(&sd, path, (const uint8_t *)"level=7", 7);

    uint16_t id = req(GIII_USBC_BACKUP, "{\"id\":\"dev.giiicon.tests.hello\"}");
    CHECK(cl.last_confirm.ask == GIII_USB_ASK_EXPORT);
    approve(true);
    const char *r = resp(id);
    CHECK_CONTAINS(r, "\"entries\":1");
    uint32_t xfer = (uint32_t)atoi(strstr(r, "\"xfer\":") + 7);
    uint32_t size = (uint32_t)atoi(strstr(r, "\"size\":") + 7);
    char want[65];
    CHECK(find_hex(r, "\"sha256\":\"", want) == 0);

    uint8_t *bk = malloc(size);
    uint32_t got = 0;
    char rd[64];
    while (got < size) {
        (void)snprintf(rd, sizeof(rd), "{\"xfer\":%u,\"offset\":%u}", (unsigned)xfer,
                       (unsigned)got);
        uint16_t rid = req(GIII_USBC_READ, rd);
        CHECK(cl.data_id == rid && cl.data_len > 4 && giii_usbp_get32(cl.data) == got);
        memcpy(bk + got, cl.data + 4, cl.data_len - 4);
        got += (uint32_t)(cl.data_len - 4);
    }
    uint8_t sha[32];
    char hex[65];
    giii_sha256(bk, size, sha);
    hexs(sha, 32, hex);
    CHECK(strcmp(hex, want) == 0);
    (void)snprintf(rd, sizeof(rd), "{\"xfer\":%u,\"offset\":%u}", (unsigned)xfer, size + 1);
    CHECK_CONTAINS(resp(req(GIII_USBC_READ, rd)), "outside the file");
    (void)snprintf(rd, sizeof(rd), "{\"xfer\":%u}", (unsigned)xfer);
    CHECK_CONTAINS(resp(req(GIII_USBC_CLOSE, rd)), "\"ok\":true");

    /* The app data changes, then the backup comes back. */
    put_bytes(&sd, path, (const uint8_t *)"level=1", 7);
    xfer = upload(bk, size, 700, false);
    char rs[96];
    (void)snprintf(rs, sizeof(rs), "{\"xfer\":%u,\"id\":\"dev.giiicon.tests.hello\"}",
                   (unsigned)xfer);
    id = req(GIII_USBC_RESTORE, rs);
    CHECK(cl.last_confirm.ask == GIII_USB_ASK_RESTORE);
    approve(true);
    CHECK_CONTAINS(resp(id), "\"entries\":1");
    int fd = sd.open(sd.ctx, path, GIII_FS_READ);
    char back[8] = {0};
    CHECK(fd >= 0 && sd.read(sd.ctx, fd, back, 7) == 7 && strcmp(back, "level=7") == 0);
    sd.close(sd.ctx, fd);
    free(bk);
}

static void test_timeouts_cancel_and_busy(void)
{
    setup();
    hello_and_pair();
    uint16_t id = req(GIII_USBC_DEV, "{\"minutes\":5}");
    now += 61LL * 1000000;
    giii_usb_server_tick(&srv, now);
    CHECK_CONTAINS(resp(id), "GIII_ERR_TIMEOUT");
    CHECK(cl.withdrawn == 1);

    id = req(GIII_USBC_DEV, "{\"minutes\":5}");
    uint16_t other = req(GIII_USBC_DEV, "{\"minutes\":6}");
    CHECK_CONTAINS(resp(other), "another request is waiting");
    char c[32];
    (void)snprintf(c, sizeof(c), "{\"req\":%u}", id);
    CHECK_CONTAINS(resp(req(GIII_USBC_CANCEL, c)), "\"ok\":true");
    CHECK_CONTAINS(resp(id), "GIII_ERR_CANCELLED");
    CHECK(cl.withdrawn == 2);
    CHECK_CONTAINS(resp(req(GIII_USBC_CANCEL, c)), "nothing to cancel");

    /* An upload left idle is dropped (and its file removed). */
    uint8_t blob[100] = {1, 2, 3};
    uint32_t x = upload(blob, sizeof(blob), 40, false);
    CHECK(x != 0);
    giii_fs_stat_t st;
    char part[64];
    (void)snprintf(part, sizeof(part), "/staging/usb-%u.bin", (unsigned)x);
    CHECK(sd.stat(sd.ctx, part, &st) == GIII_OK);
    now += 31LL * 1000000;
    giii_usb_server_tick(&srv, now);
    CHECK(sd.stat(sd.ctx, part, &st) != GIII_OK);
    char ins[64];
    (void)snprintf(ins, sizeof(ins), "{\"xfer\":%u}", (unsigned)x);
    CHECK_CONTAINS(resp(req(GIII_USBC_INSTALL, ins)), "no such upload");

    /* A partial upload is removed when the cable goes. */
    char hex[65];
    memset(hex, 'a', 64);
    hex[64] = '\0';
    char json[128];
    (void)snprintf(json, sizeof(json), "{\"size\":1000,\"sha256\":\"%s\"}", hex);
    const char *r = resp(req(GIII_USBC_UPLOAD, json));
    x = (uint32_t)atoi(strstr(r, "\"xfer\":") + 7);
    (void)snprintf(part, sizeof(part), "/staging/usb-%u.part", (unsigned)x);
    CHECK(sd.stat(sd.ctx, part, &st) == GIII_OK);
    giii_usb_server_disconnect(&srv);
    CHECK(sd.stat(sd.ctx, part, &st) != GIII_OK);

    /* Bounds: size limits, bad hashes, volume exported over MSC. */
    hello_and_pair();
    CHECK_CONTAINS(resp(req(GIII_USBC_UPLOAD, "{\"size\":10,\"sha256\":\"zz\"}")), "64 lowercase");
    (void)snprintf(json, sizeof(json), "{\"size\":%u,\"sha256\":\"%s\"}", 64u << 20, hex);
    CHECK_CONTAINS(resp(req(GIII_USBC_UPLOAD, json)), "over the");
    (void)snprintf(json, sizeof(json), "{\"size\":%u,\"sha256\":\"%s\"}", 6u << 20, hex);
    CHECK_CONTAINS(resp(req(GIII_USBC_UPLOAD, json)), "GIII_ERR_NO_SPACE");
    cl.busy = true;
    CHECK_CONTAINS(resp(req(GIII_USBC_UPLOAD, json)), "SD exported to the PC");
    CHECK_CONTAINS(resp(req(GIII_USBC_RUN, "{\"id\":\"x\"}")), "GIII_ERR_BUSY");
    CHECK_CONTAINS(resp(req(GIII_USBC_LIST, "")), "\"ok\":true"); /* reading the DB is fine */
    cl.busy = false;

    /* Prompts disappear with the PC. */
    req(GIII_USBC_DEV, "{\"minutes\":5}");
    giii_usb_server_disconnect(&srv);
    CHECK(cl.withdrawn == 3);
    CHECK(giii_usb_answer(&srv, cl.last_confirm.token, true) == GIII_ERR_STALE_HANDLE);
    CHECK(cl.link == GIII_USB_LINK_CHARGE);
    giii_usb_server_deinit(&srv);
    giii_pkgmgr_deinit(&pm);
}

/* --- MSC ---------------------------------------------------------------------------------- */

static struct {
    int quiesce_left;
    giii_err_t quiesce_err;
    bool mounted, exposed, mount_fails;
    int imports;
    bool unclean;
    int formats;
} vol;

static giii_err_t m_quiesce(void *ctx, char *why, size_t n)
{
    (void)ctx;
    if (vol.quiesce_err != GIII_OK) {
        (void)snprintf(why, n, "recording in progress");
        return vol.quiesce_err;
    }
    return vol.quiesce_left-- > 0 ? GIII_ERR_AGAIN : GIII_OK;
}
static giii_err_t m_unmount(void *ctx)
{
    (void)ctx;
    vol.mounted = false;
    return GIII_OK;
}
static giii_err_t m_mount(void *ctx)
{
    (void)ctx;
    if (vol.mount_fails) {
        return GIII_ERR_CORRUPT;
    }
    vol.mounted = true;
    return GIII_OK;
}
static giii_err_t m_expose(void *ctx, bool on)
{
    (void)ctx;
    CHECK(!(on && vol.mounted)); /* never both */
    vol.exposed = on;
    return GIII_OK;
}
static giii_err_t m_format(void *ctx)
{
    (void)ctx;
    vol.formats++;
    vol.mount_fails = false;
    return GIII_OK;
}
static void m_import(void *ctx, bool unclean)
{
    (void)ctx;
    vol.imports++;
    vol.unclean = unclean;
}

static void test_msc_state_machine(void)
{
    memset(&vol, 0, sizeof(vol));
    vol.mounted = true;
    giii_msc_ops_t ops = {.quiesce = m_quiesce,
                          .unmount = m_unmount,
                          .mount = m_mount,
                          .expose = m_expose,
                          .format = m_format,
                          .import = m_import};
    static giii_msc_t m;
    giii_msc_init(&m, &ops);
    char why[96];
    CHECK(giii_msc_acquire(&m, "game", why, sizeof(why)) == GIII_OK);

    /* A recorder that refuses keeps the volume where it is. */
    vol.quiesce_err = GIII_ERR_BUSY;
    CHECK(giii_msc_start(&m, 0, why, sizeof(why)) == GIII_ERR_BUSY);
    CHECK_CONTAINS(why, "recording");
    CHECK(vol.mounted && !vol.exposed && m.state == GIII_MSC_NORMAL);

    /* Apps take a few ticks to stop. */
    vol.quiesce_err = GIII_OK;
    vol.quiesce_left = 2;
    CHECK(giii_msc_start(&m, 0, why, sizeof(why)) == GIII_OK);
    CHECK(m.state == GIII_MSC_QUIESCE && vol.mounted);
    CHECK(giii_msc_acquire(&m, "cdc install", why, sizeof(why)) == GIII_ERR_BUSY);
    giii_msc_tick(&m, 1000);
    giii_msc_tick(&m, 2000);
    CHECK(m.state == GIII_MSC_EXPORTED && !vol.mounted && vol.exposed);
    CHECK(giii_msc_acquire(&m, "recorder", why, sizeof(why)) == GIII_ERR_BUSY);
    CHECK_CONTAINS(why, "connected to a PC");
    CHECK(giii_msc_start(&m, 0, why, sizeof(why)) == GIII_ERR_BUSY);

    /* Clean eject: remount, import, back to normal. */
    giii_msc_host_event(&m, GIII_MSC_HOST_ATTACH);
    giii_msc_host_event(&m, GIII_MSC_HOST_EJECT);
    CHECK(!vol.exposed && m.state == GIII_MSC_EJECTED);
    giii_msc_host_event(&m, GIII_MSC_HOST_GONE); /* cable after eject: nothing */
    giii_msc_tick(&m, 3000);
    CHECK(m.state == GIII_MSC_NORMAL && vol.mounted && vol.imports == 1 && !vol.unclean);

    /* Cable pulled while the PC had it: unclean. */
    CHECK(giii_msc_start(&m, 4000, why, sizeof(why)) == GIII_OK);
    giii_msc_host_event(&m, GIII_MSC_HOST_ATTACH);
    giii_msc_host_event(&m, GIII_MSC_HOST_GONE);
    giii_msc_tick(&m, 5000);
    CHECK(vol.imports == 2 && vol.unclean && m.unclean_count == 1);

    /* A charger (never attached) is not unclean; "done" on the device withdraws the medium. */
    CHECK(giii_msc_start(&m, 6000, why, sizeof(why)) == GIII_OK);
    giii_msc_finish(&m);
    giii_msc_tick(&m, 7000);
    CHECK(vol.imports == 3 && !vol.unclean && m.state == GIII_MSC_NORMAL);

    /* Broken volume: FAILED until recovered (reformat). */
    CHECK(giii_msc_start(&m, 8000, why, sizeof(why)) == GIII_OK);
    vol.mount_fails = true;
    giii_msc_host_event(&m, GIII_MSC_HOST_EJECT);
    giii_msc_tick(&m, 9000);
    CHECK(m.state == GIII_MSC_FAILED && giii_msc_busy(&m));
    CHECK(giii_msc_recover(&m, false) == GIII_ERR_CORRUPT);
    CHECK(giii_msc_recover(&m, true) == GIII_OK && vol.formats == 1 && !giii_msc_busy(&m));

    /* Stuck apps: gives up after the timeout and stays mounted. */
    vol.quiesce_left = 1000;
    CHECK(giii_msc_start(&m, 10000, why, sizeof(why)) == GIII_OK);
    giii_msc_tick(&m, 10000 + 11LL * 1000000);
    CHECK(m.state == GIII_MSC_NORMAL && vol.mounted && !vol.exposed);
    CHECK_CONTAINS(m.why, "did not stop");
}

static void test_import(void)
{
    setup();
    static giii_memfs_t vmem;
    static giii_fs_t v;
    giii_memfs_free(&vmem);
    giii_memfs_init(&vmem, &v, 2u << 20);
    CHECK(load_fixture(&v, "hello-signed.giii", "/hello-signed.giii") > 0);
    CHECK(load_fixture(&v, "native-signed.giii", "/native.giii") > 0);
    CHECK(load_fixture(&v, "hello-signed.giii", "/._hello-signed.giii") > 0);
    CHECK(load_fixture(&v, "theme-signed.giii", "/RETRO.GIII") > 0);
    put_bytes(&v, "/.DS_Store", (const uint8_t *)"x", 1);
    put_bytes(&v, "/big.giii.part", (const uint8_t *)"x", 1);
    put_bytes(&v, "/notes.txt", (const uint8_t *)"x", 1);
    put_bytes(&v, "/empty.giii", (const uint8_t *)"", 0);
    uint8_t *blob;
    long n = file_bytes("hello-unsigned.giii", &blob);
    put_bytes(&v, "/torn.giii", blob, (size_t)n / 2);
    put_bytes(&v, "/unsigned.giii", blob, (size_t)n);
    free(blob);
    giii_fs_mkdirs(&v, "/.Trashes");

    static giii_import_list_t l;
    CHECK(giii_import_scan(&v, "/", false, &l) == GIII_OK);
    CHECK(l.ready == 4 && l.partial == 2 && l.aux == 3 && l.corrupt == 1 && l.not_pkg == 1);
    giii_import_item_t *hello = NULL, *native = NULL, *torn = NULL, *uns = NULL, *theme = NULL;
    for (int i = 0; i < l.count; i++) {
        giii_import_item_t *it = &l.items[i];
        if (strcmp(it->name, "hello-signed.giii") == 0) {
            hello = it;
        } else if (strcmp(it->name, "native.giii") == 0) {
            native = it;
        } else if (strcmp(it->name, "torn.giii") == 0) {
            torn = it;
        } else if (strcmp(it->name, "unsigned.giii") == 0) {
            uns = it;
        } else if (strcmp(it->name, "RETRO.GIII") == 0) {
            theme = it;
        }
    }
    CHECK(hello && native && torn && uns && theme);
    CHECK(hello->status == GIII_IMPORT_READY && hello->is_signed && !hello->native);
    CHECK(giii_import_needs(hello) == 0);
    CHECK(native->native && giii_import_needs(native) == GIII_IMPORT_OK_NATIVE);
    CHECK(giii_import_needs(uns) == GIII_IMPORT_OK_UNSIGNED);
    CHECK(torn->status == GIII_IMPORT_CORRUPT);

    /* Consent is per kind: an "unsigned OK" does not cover native code. */
    CHECK(giii_import_apply(&v, "/", &pm, native, GIII_IMPORT_OK_UNSIGNED) == GIII_ERR_DENIED);
    CHECK_CONTAINS(native->why, "native code");
    CHECK(giii_import_apply(&v, "/", &pm, native, GIII_IMPORT_OK_NATIVE) == GIII_OK);
    CHECK(giii_import_apply(&v, "/", &pm, hello, 0) == GIII_OK);
    CHECK(hello->status == GIII_IMPORT_INSTALLED);
    /* The PC swaps the file after the scan: what was approved is not what gets installed. */
    CHECK(load_fixture(&v, "native-signed.giii", "/RETRO.GIII") > 0);
    CHECK(giii_import_apply(&v, "/", &pm, theme, 0) == GIII_ERR_DENIED);
    CHECK(load_fixture(&v, "theme-signed.giii", "/RETRO.GIII") > 0);
    CHECK(giii_import_apply(&v, "/", &pm, theme, 0) == GIII_OK);
    giii_fs_stat_t st;
    CHECK(v.stat(v.ctx, "/done/hello-signed.giii", &st) == GIII_OK);
    CHECK(v.stat(v.ctx, "/hello-signed.giii", &st) != GIII_OK);
    CHECK(giii_pkgmgr_find(&pm, "dev.giiicon.tests.native") != NULL);
    CHECK(giii_import_apply(&v, "/", &pm, torn, GIII_IMPORT_OK_UNSIGNED) == GIII_ERR_STATE);
    /* Same id as the signed one, other publisher: refused, the file stays for a decision. */
    CHECK(giii_import_apply(&v, "/", &pm, uns, GIII_IMPORT_OK_UNSIGNED) == GIII_ERR_DENIED);
    CHECK(v.stat(v.ctx, "/unsigned.giii", &st) == GIII_OK);

    /* After an unclean removal the torn copy is reported as incomplete, not as corrupt. */
    CHECK(giii_import_scan(&v, "/", true, &l) == GIII_OK);
    bool seen = false;
    for (int i = 0; i < l.count; i++) {
        if (strcmp(l.items[i].name, "torn.giii") == 0) {
            seen = l.items[i].status == GIII_IMPORT_PARTIAL;
        }
    }
    CHECK(seen);
    giii_memfs_free(&vmem);
    giii_usb_server_deinit(&srv);
    giii_pkgmgr_deinit(&pm);
    giii_memfs_free(&sd_mem);
    giii_memfs_free(&sys_mem);
}

/* --- OS updates (#28) ---------------------------------------------------------------------- */

static struct {
    uint8_t img[8192];
    size_t len;
    int begins, aborts, finishes, keys;
    bool last_revoke;
    uint8_t last_key[32];
} os;

static giii_err_t os_check(void *ctx, const uint8_t *h, size_t n, char *detail, size_t cap)
{
    (void)ctx;
    if (n != GIII_USB_OS_HEADER || memcmp(h, "GOS1", 4) != 0 || h[8] == 'X') {
        (void)snprintf(detail, cap, "for board X; this device is m5stack-cores3-lite");
        return GIII_ERR_INCOMPATIBLE;
    }
    (void)snprintf(detail, cap, "0.1.0 -> 0.2.0");
    return GIII_OK;
}
static giii_err_t os_begin(void *ctx, char *why, size_t n)
{
    (void)ctx;
    (void)why;
    (void)n;
    os.begins++;
    os.len = 0;
    return GIII_OK;
}
static giii_err_t os_write(void *ctx, const uint8_t *d, size_t n, char *why, size_t wn)
{
    (void)ctx;
    if (os.len + n > sizeof(os.img)) {
        (void)snprintf(why, wn, "does not fit");
        return GIII_ERR_NO_SPACE;
    }
    memcpy(os.img + os.len, d, n);
    os.len += n;
    return GIII_OK;
}
static giii_err_t os_finish(void *ctx, char *why, size_t n)
{
    (void)ctx;
    (void)why;
    (void)n;
    os.finishes++;
    return GIII_OK;
}
static void os_abort(void *ctx)
{
    (void)ctx;
    os.aborts++;
}
static giii_err_t os_key(void *ctx, const uint8_t pub[32], bool revoke, char *why, size_t n)
{
    (void)ctx;
    (void)why;
    (void)n;
    os.keys++;
    os.last_revoke = revoke;
    memcpy(os.last_key, pub, 32);
    return GIII_OK;
}

static uint16_t os_request(const uint8_t *img, size_t len, bool wrong_sha)
{
    uint8_t sha[32];
    giii_sha256(img, len, sha);
    sha[0] ^= wrong_sha ? 1 : 0;
    char hex[65], hhex[(size_t)GIII_USB_OS_HEADER * 2 + 1];
    hexs(sha, 32, hex);
    hexs(img, GIII_USB_OS_HEADER, hhex);
    static char json[700];
    (void)snprintf(json, sizeof(json), "{\"size\":%zu,\"sha256\":\"%s\",\"header\":\"%s\"}", len,
                   hex, hhex);
    return req(GIII_USBC_OS_UPDATE, json);
}

static void os_stream(uint32_t xfer, const uint8_t *img, size_t len, size_t upto)
{
    for (size_t off = 0; off < upto; off += 700) {
        size_t n = upto - off < 700 ? upto - off : 700;
        uint8_t p[4 + 700];
        giii_usbp_put32(p, (uint32_t)off);
        memcpy(p + 4, img + off, n);
        uint8_t f[GIII_USBP_FRAME_MAX];
        size_t fn =
            giii_usbp_encode(f, sizeof(f), GIII_USBP_DATA, ++cl.next_id, (uint16_t)xfer, p, 4 + n);
        giii_usb_server_feed(&srv, f, fn, now);
    }
    (void)len;
}

static void test_os_update(void)
{
    setup();
    memset(&os, 0, sizeof(os));
    srv.cfg.os_check = os_check;
    srv.cfg.os_begin = os_begin;
    srv.cfg.os_write = os_write;
    srv.cfg.os_finish = os_finish;
    srv.cfg.os_abort = os_abort;
    srv.cfg.os_key = os_key;
    static uint8_t img[3000];
    for (size_t i = 0; i < sizeof(img); i++) {
        img[i] = (uint8_t)(i * 13);
    }
    memcpy(img, "GOS1", 4);
    img[8] = 'm';
    CHECK_CONTAINS(resp(req(GIII_USBC_HELLO, "{\"proto\":[1,1]}")), "\"ok\":true");
    CHECK_CONTAINS(resp(os_request(img, sizeof(img), false)), "not paired");
    uint16_t p = req(GIII_USBC_PAIR, "{}");
    approve(true);
    CHECK_CONTAINS(resp(p), "\"ok\":true");

    /* refused on the header alone: no prompt, nothing begun */
    img[8] = 'X';
    int confirms = cl.confirms;
    CHECK_CONTAINS(resp(os_request(img, sizeof(img), false)), "for board X");
    CHECK(cl.confirms == confirms && os.begins == 0);
    img[8] = 'm';
    CHECK_CONTAINS(resp(req(GIII_USBC_OS_UPDATE, "{\"size\":3}")), "GIII_ERR_INVALID_ARG");

    /* declined on the device */
    uint16_t r = os_request(img, sizeof(img), false);
    CHECK(cl.last_confirm.ask == GIII_USB_ASK_OS_UPDATE);
    CHECK_CONTAINS(cl.last_confirm.detail, "0.1.0 -> 0.2.0");
    approve(false);
    CHECK_CONTAINS(resp(r), "declined");
    CHECK(os.begins == 0);

    /* approved: the whole file streams into the slot */
    r = os_request(img, sizeof(img), false);
    approve(true);
    const char *x = strstr(resp(r), "\"xfer\":");
    CHECK(x != NULL);
    uint32_t xfer = x != NULL ? (uint32_t)atoi(x + 7) : 0;
    os_stream(xfer, img, sizeof(img), sizeof(img));
    CHECK_CONTAINS(resp(cl.next_id), "\"restart\":true");
    CHECK(os.len == sizeof(img) && memcmp(os.img, img, sizeof(img)) == 0);
    CHECK(os.finishes == 1 && os.aborts == 0);

    /* a wrong whole-file hash: never finished, the slot write is undone */
    r = os_request(img, sizeof(img), true);
    approve(true);
    x = strstr(resp(r), "\"xfer\":");
    xfer = x != NULL ? (uint32_t)atoi(x + 7) : 0;
    os_stream(xfer, img, sizeof(img), sizeof(img));
    CHECK_CONTAINS(resp(cl.next_id), "SHA-256 does not match");
    CHECK(os.finishes == 1 && os.aborts == 1);

    /* the cable goes halfway */
    r = os_request(img, sizeof(img), false);
    approve(true);
    x = strstr(resp(r), "\"xfer\":");
    xfer = x != NULL ? (uint32_t)atoi(x + 7) : 0;
    os_stream(xfer, img, sizeof(img), 1400);
    giii_usb_server_disconnect(&srv);
    CHECK(os.aborts == 2 && os.finishes == 1);

    /* the owner's own OS key */
    CHECK_CONTAINS(resp(req(GIII_USBC_HELLO, "{\"proto\":[1,1]}")), "\"ok\":true");
    p = req(GIII_USBC_PAIR, "{}");
    approve(true);
    char pub[65];
    memset(pub, 'a', 64);
    pub[64] = '\0';
    char json[120];
    (void)snprintf(json, sizeof(json), "{\"pub\":\"%s\"}", pub);
    r = req(GIII_USBC_OS_KEY, json);
    CHECK(cl.last_confirm.ask == GIII_USB_ASK_OS_KEY);
    CHECK_CONTAINS(cl.last_confirm.detail, "can replace this device's OS");
    approve(true);
    CHECK_CONTAINS(resp(r), "\"ok\":true");
    CHECK(os.keys == 1 && !os.last_revoke && os.last_key[0] == 0xaa);
    (void)snprintf(json, sizeof(json), "{\"pub\":\"%s\",\"revoke\":true}", pub);
    r = req(GIII_USBC_OS_KEY, json);
    approve(true);
    CHECK(os.keys == 2 && os.last_revoke);
}

int main(void)
{
    RUN(test_framing);
    RUN(test_trust_ladder);
    RUN(test_info_fits_negotiated_payload);
    RUN(test_upload_and_install);
    RUN(test_dev_session_and_native);
    RUN(test_backup_restore);
    RUN(test_timeouts_cancel_and_busy);
    RUN(test_msc_state_machine);
    RUN(test_import);
    RUN(test_os_update);
    TEST_EXIT();
}
