#include <stdlib.h>

#include "giii/camera/camera.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii_test.h"

static giii_platform_fake_t s_fake;
static giii_platform_t s_plat;
static giii_supervisor_t s_sup;
static giii_app_instance_t s_apps[4];
static giii_owner_t s_a, s_b;

static giii_err_t rt_create(void *ctx, giii_app_instance_t *inst, void **state)
{
    (void)ctx;
    *state = inst;
    return GIII_OK;
}

static giii_err_t rt_deliver(void *ctx, giii_app_instance_t *inst, void *state,
                             const giii_event_t *ev)
{
    (void)ctx;
    (void)inst;
    (void)state;
    (void)ev;
    return GIII_OK;
}

static const giii_runtime_t s_rt = {.name = "t", .create = rt_create, .deliver = rt_deliver};
static const giii_app_desc_t s_cam_app = {.id = "dev.t.camera",
                                          .sdk_min = GIII_SDK_VERSION,
                                          .runtime = "t",
                                          .permissions = GIII_PERM_CAMERA};
static const giii_app_desc_t s_other = {.id = "dev.t.other",
                                        .sdk_min = GIII_SDK_VERSION,
                                        .runtime = "t",
                                        .permissions = GIII_PERM_CAMERA};

/* fake backend */
static int s_starts, s_stops, s_releases;
static giii_err_t s_start_result;
static uint32_t s_psram = 4u << 20;

static giii_err_t be_start(void *ctx, const giii_cam_mode_t *m, uint8_t buffers)
{
    (void)ctx;
    (void)m;
    (void)buffers;
    s_starts++;
    return s_start_result;
}
static void be_stop(void *ctx)
{
    (void)ctx;
    s_stops++;
}
static void be_release(void *ctx, void *ref)
{
    (void)ctx;
    (void)ref;
    s_releases++;
}
static uint32_t free_psram(void *ctx)
{
    (void)ctx;
    return s_psram;
}

typedef struct {
    giii_owner_t owner;
    uint8_t ev;
    uint16_t frame;
    int32_t value;
    giii_err_t err;
} cev_t;
static cev_t s_ev[64];
static int s_nev;
static int s_indicator;

static void on_ev(void *ctx, giii_owner_t owner, uint8_t ev, uint16_t frame, int32_t value,
                  giii_err_t err)
{
    (void)ctx;
    if (s_nev < 64) {
        s_ev[s_nev++] = (cev_t){owner, ev, frame, value, err};
    }
}
static void on_ind(void *ctx, bool on)
{
    (void)ctx;
    s_indicator = on;
}

static giii_camera_t s_c;

static void setup(void)
{
    giii_platform_fake_init(&s_fake, &s_plat);
    giii_supervisor_config_t sc = {.platform = &s_plat, .max_apps = 4, .mem_pool_bytes = 1000};
    giii_sup_init(&s_sup, &sc, s_apps);
    giii_sup_add_runtime(&s_sup, &s_rt);
    char why[64];
    giii_sup_launch(&s_sup, &s_cam_app, true, &s_a, why, sizeof(why));
    giii_sup_launch(&s_sup, &s_other, false, &s_b, why, sizeof(why));
    giii_sup_grant(&s_sup, s_a, GIII_PERM_CAMERA);
    giii_sup_grant(&s_sup, s_b, GIII_PERM_CAMERA);
    s_starts = s_stops = s_releases = 0;
    s_start_result = GIII_OK;
    s_psram = 4u << 20;
    s_nev = 0;
    s_indicator = 0;
    giii_camera_config_t cfg = {
        .backend = {.start = be_start, .stop = be_stop, .release = be_release},
        .sup = &s_sup,
        .deliver = on_ev,
        .indicator = on_ind,
        .free_psram = free_psram};
    CHECK(giii_camera_init(&s_c, &cfg) == GIII_OK);
    CHECK(giii_camera_attach(&s_c) == GIII_OK);
    giii_camera_set_foreground(&s_c, s_a);
}

static const giii_cam_mode_t k_qvga = {320, 240, GIII_PIX_RGB565, 15};
static const giii_cam_mode_t k_qqvga = {160, 120, GIII_PIX_RGB565, 15};

static uint8_t s_pix[640 * 480 * 2];

static giii_frame_t frame(const giii_cam_mode_t *m, uint32_t seq)
{
    giii_frame_t f = {.data = s_pix,
                      .len = (size_t)m->w * m->h * giii_pix_bytes(m->fmt),
                      .w = m->w,
                      .h = m->h,
                      .stride = (uint16_t)(m->w * giii_pix_bytes(m->fmt)),
                      .fmt = m->fmt,
                      .seq = seq,
                      .be_ref = (void *)(uintptr_t)(seq + 1)};
    return f;
}

static int count_ev(uint8_t ev)
{
    int n = 0;
    for (int i = 0; i < s_nev; i++) {
        n += s_ev[i].ev == ev;
    }
    return n;
}

static void test_modes_and_offers(void)
{
    setup();
    giii_cam_mode_t modes[32];
    size_t n = giii_camera_modes(&s_c, modes, 32);
    CHECK(n == 15);
    char why[128];
    giii_cam_mode_t jpeg = {320, 240, GIII_PIX_JPEG, 15};
    CHECK(giii_camera_check(&s_c, &jpeg, 2, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "no JPEG");
    giii_cam_mode_t odd = {300, 200, GIII_PIX_RGB565, 15};
    CHECK(giii_camera_check(&s_c, &odd, 2, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK(giii_camera_check(&s_c, &k_qvga, 1, why, sizeof(why)) == GIII_ERR_INVALID_ARG);
    CHECK(giii_camera_check(&s_c, &k_qvga, 2, why, sizeof(why)) == GIII_OK);
    giii_cam_mode_t vga = {640, 480, GIII_PIX_RGB565, 10};
    CHECK(giii_camera_check(&s_c, &vga, 3, why, sizeof(why)) == GIII_OK);
    s_psram = 2u << 20;
    CHECK(giii_camera_check(&s_c, &vga, 4, why, sizeof(why)) == GIII_ERR_NO_MEM);
    CHECK_CONTAINS(why, "KB");
    s_psram = 4u << 20;
    giii_camera_set_load(&s_c, GIII_LOAD_WIFI);
    CHECK(giii_camera_check(&s_c, &vga, 2, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "Wi-Fi");
    CHECK(giii_camera_check(&s_c, &k_qvga, 2, why, sizeof(why)) ==
          GIII_ERR_UNSUPPORTED); /* 15 fps */
    giii_cam_mode_t qvga10 = k_qvga;
    qvga10.fps = 10;
    CHECK(giii_camera_check(&s_c, &qvga10, 2, why, sizeof(why)) == GIII_OK);
    giii_camera_set_load(&s_c, GIII_LOAD_WIFI | GIII_LOAD_RECORDING);
    CHECK(giii_camera_check(&s_c, &qvga10, 2, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK(giii_camera_check(&s_c, &k_qqvga, 2, why, sizeof(why)) == GIII_OK);
    CHECK(!s_c.offers[0].measured); /* design values until hardware results replace them */
}

static void test_permission_and_exclusive_use(void)
{
    setup();
    char why[96];
    giii_sup_revoke(&s_sup, s_a, GIII_PERM_CAMERA);
    CHECK(giii_camera_open(&s_c, s_a, &k_qvga, 3, why, sizeof(why)) == GIII_ERR_DENIED);
    giii_sup_grant(&s_sup, s_a, GIII_PERM_CAMERA);
    CHECK(giii_camera_open(&s_c, s_b, &k_qvga, 3, why, sizeof(why)) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "foreground");
    s_start_result = GIII_ERR_UNAVAILABLE;
    CHECK(giii_camera_open(&s_c, s_a, &k_qvga, 3, why, sizeof(why)) == GIII_ERR_UNAVAILABLE);
    CHECK(!giii_camera_in_use(&s_c) && !s_indicator); /* recoverable: nothing half-open */
    s_start_result = GIII_OK;
    CHECK(giii_camera_open(&s_c, s_a, &k_qvga, 3, why, sizeof(why)) == GIII_OK);
    CHECK(s_indicator && giii_camera_in_use(&s_c));
    giii_camera_set_foreground(&s_c, s_a);
    CHECK(giii_camera_open(&s_c, s_a, &k_qvga, 3, why, sizeof(why)) == GIII_ERR_BUSY);
    CHECK(giii_camera_close(&s_c, s_b) == GIII_ERR_STATE);
    CHECK(giii_camera_close(&s_c, s_a) == GIII_OK && !s_indicator && s_stops == 1);
}

static void test_frames_backpressure_expiry(void)
{
    setup();
    char why[96];
    CHECK(giii_camera_open(&s_c, s_a, &k_qvga, 3, why, sizeof(why)) == GIII_OK);
    /* a pixel pattern: pixel (x, y) = x + y */
    for (int i = 0; i < 320 * 240; i++) {
        uint16_t v = (uint16_t)((i % 320) + (i / 320));
        s_pix[i * 2] = (uint8_t)v;
        s_pix[i * 2 + 1] = (uint8_t)(v >> 8);
    }
    giii_frame_t f = frame(&k_qvga, 0);
    giii_camera_frame_in(&s_c, &f, 0);
    CHECK(count_ev(GIII_CAM_EV_FRAME) == 1);
    uint16_t id = s_ev[0].frame;
    const giii_frame_t *v = giii_camera_frame(&s_c, s_a, id);
    CHECK(v != NULL && v->w == 320 && v->data == s_pix); /* lent in place, not copied */
    CHECK(giii_camera_frame(&s_c, s_b, id) == NULL);
    uint8_t out[64];
    size_t len = 0;
    giii_img_rect_t r = {10, 20, 4, 2};
    CHECK(giii_camera_copy(&s_c, s_a, id, &r, GIII_PIX_RGB565, out, sizeof(out), &len) == GIII_OK);
    CHECK(len == 16 && out[0] == 30 && out[8] == 31);
    CHECK(giii_camera_copy(&s_c, s_a, id, &r, GIII_PIX_GRAY8, out, sizeof(out), &len) == GIII_OK &&
          len == 8);
    giii_img_rect_t outside = {318, 0, 4, 1};
    CHECK(giii_camera_copy(&s_c, s_a, id, &outside, GIII_PIX_RGB565, out, sizeof(out), &len) ==
          GIII_ERR_INVALID_ARG);
    CHECK(giii_camera_copy(&s_c, s_a, id, NULL, GIII_PIX_RGB565, out, sizeof(out), &len) ==
          GIII_ERR_OVERFLOW);
    CHECK(giii_camera_copy(&s_c, s_a, id, &r, GIII_PIX_YUV422, out, sizeof(out), &len) ==
          GIII_ERR_UNSUPPORTED);
    /* 3 buffers: the app may hold 2, the third frame is dropped */
    f = frame(&k_qvga, 1);
    giii_camera_frame_in(&s_c, &f, 1000);
    f = frame(&k_qvga, 2);
    giii_camera_frame_in(&s_c, &f, 2000);
    f = frame(&k_qvga, 3);
    giii_camera_frame_in(&s_c, &f, 3000);
    CHECK(count_ev(GIII_CAM_EV_FRAME) == 2 && count_ev(GIII_CAM_EV_DROPPED) == 1);
    CHECK(s_c.dropped == 2 && s_releases == 2);
    CHECK(giii_camera_release(&s_c, s_a, id) == GIII_OK && s_releases == 3);
    CHECK(giii_camera_release(&s_c, s_a, id) == GIII_ERR_STALE_HANDLE);
    f = frame(&k_qvga, 4);
    giii_camera_frame_in(&s_c, &f, 4000);
    CHECK(count_ev(GIII_CAM_EV_FRAME) == 3);
    CHECK(s_ev[s_nev - 2].ev == GIII_CAM_EV_DROPPED && s_ev[s_nev - 2].value == 2);
    /* holding too long: taken back */
    giii_camera_tick(&s_c, 600000);
    CHECK(count_ev(GIII_CAM_EV_EXPIRED) == 2 && s_c.expired == 2 && s_releases == 5);
    /* malformed frames never reach the app */
    giii_frame_t bad = frame(&k_qvga, 5);
    bad.h = 200;
    int events = s_nev;
    giii_camera_frame_in(&s_c, &bad, 700000);
    bad = frame(&k_qvga, 6);
    bad.len = 100;
    giii_camera_frame_in(&s_c, &bad, 700000);
    CHECK(s_nev == events && s_c.invalid == 2 && s_releases == 7);
}

static void test_stops_and_reclaim(void)
{
    setup();
    char why[96];
    giii_frame_t f = frame(&k_qvga, 0);
    /* background */
    CHECK(giii_camera_open(&s_c, s_a, &k_qvga, 3, why, sizeof(why)) == GIII_OK);
    giii_camera_frame_in(&s_c, &f, 0);
    giii_camera_set_foreground(&s_c, s_b);
    CHECK(!giii_camera_in_use(&s_c) && !s_indicator && s_releases == 1);
    CHECK(s_ev[s_nev - 1].ev == GIII_CAM_EV_STOPPED && s_ev[s_nev - 1].err == GIII_ERR_STATE);
    /* revoke */
    giii_camera_set_foreground(&s_c, s_a);
    CHECK(giii_camera_open(&s_c, s_a, &k_qvga, 3, why, sizeof(why)) == GIII_OK);
    giii_sup_revoke(&s_sup, s_a, GIII_PERM_CAMERA);
    CHECK(!giii_camera_in_use(&s_c) && s_ev[s_nev - 1].err == GIII_ERR_DENIED);
    /* crash: closed without telling the dead app; the next app can use the camera */
    giii_sup_grant(&s_sup, s_a, GIII_PERM_CAMERA);
    CHECK(giii_camera_open(&s_c, s_a, &k_qvga, 3, why, sizeof(why)) == GIII_OK);
    giii_camera_frame_in(&s_c, &f, 0);
    int events = s_nev;
    giii_sup_fault(&s_sup, s_a, GIII_ERR_CORRUPT);
    CHECK(!giii_camera_in_use(&s_c) && s_nev == events && !s_indicator);
    giii_camera_frame_in(&s_c, &f, 0); /* a late frame goes straight back */
    CHECK(s_releases == 3);
    giii_camera_set_foreground(&s_c, s_b);
    CHECK(giii_camera_open(&s_c, s_b, &k_qvga, 3, why, sizeof(why)) == GIII_OK);
    /* sensor error mid-stream */
    giii_camera_error(&s_c, GIII_ERR_IO);
    CHECK(!giii_camera_in_use(&s_c) && s_ev[s_nev - 1].owner == s_b &&
          s_ev[s_nev - 1].err == GIII_ERR_IO);
}

static void test_image_ops(void)
{
    /* 4x2 RGB565: red, green, blue, white / black, grey, red, red */
    uint16_t px[8] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000, 0x8410, 0xF800, 0xF800};
    uint8_t buf[16];
    for (int i = 0; i < 8; i++) {
        buf[i * 2] = (uint8_t)px[i];
        buf[i * 2 + 1] = (uint8_t)(px[i] >> 8);
    }
    giii_image_t img = {buf, 4, 2, 8, GIII_PIX_RGB565};
    giii_color_stats_t cs;
    giii_img_rect_t red = {0, 0, 1, 1}, green = {1, 0, 1, 1}, blue = {2, 0, 1, 1},
                    grey = {1, 1, 1, 1};
    CHECK(giii_img_color_stats(&img, &red, &cs) == GIII_OK && cs.r == 255 && cs.hue_bucket == 0);
    CHECK(giii_img_color_stats(&img, &green, &cs) == GIII_OK && cs.hue_bucket == 4);
    CHECK(giii_img_color_stats(&img, &blue, &cs) == GIII_OK && cs.hue_bucket == 8);
    CHECK(giii_img_color_stats(&img, &grey, &cs) == GIII_OK && cs.hue_bucket == 255);
    giii_img_rect_t off = {3, 1, 2, 1};
    CHECK(giii_img_color_stats(&img, &off, &cs) == GIII_ERR_INVALID_ARG);
    uint8_t g[8];
    giii_image_t gray = {.data = g};
    CHECK(giii_img_gray(&img, &gray) == GIII_OK && gray.w == 4 && g[3] == 255 && g[4] == 0);
    uint8_t rot[16];
    giii_image_t r = {.data = rot};
    CHECK(giii_img_rotate(&img, 1, &r) == GIII_OK && r.w == 2 && r.h == 4);
    /* clockwise: the bottom-left pixel (black) becomes the top-left */
    CHECK(rot[0] == 0x00 && rot[1] == 0x00 && rot[2] == 0x00 && rot[3] == 0xF8);
    uint8_t small[4];
    giii_image_t s = {.data = small, .w = 2, .h = 1};
    CHECK(giii_img_resize(&img, &s) == GIII_OK && small[0] == 0x00 && small[1] == 0xF8);
    giii_frame_t fr = {.data = buf, .len = 16, .w = 4, .h = 2, .stride = 8, .fmt = GIII_PIX_RGB565};
    uint8_t crop[8];
    giii_image_t c = {.data = crop};
    giii_img_rect_t cr = {2, 0, 2, 2};
    CHECK(giii_img_crop(&fr, &cr, &c) == GIII_OK && c.w == 2 && crop[0] == 0x1F);
    uint8_t bmp[128];
    size_t n = giii_img_bmp(&img, bmp, sizeof(bmp));
    CHECK(n == giii_img_bmp_size(4, 2) && n == 54 + 12 * 2);
    CHECK(bmp[0] == 'B' && bmp[1] == 'M' && bmp[28] == 24);
    /* bottom-up, BGR: the first stored pixel is the bottom-left (black), then grey */
    CHECK(bmp[54] == 0 && bmp[54 + 3] > 120 && bmp[54 + 12 + 2] == 255 && bmp[54 + 12] == 0);
    CHECK(giii_img_bmp(&img, bmp, 40) == 0);
    giii_img_registry_t reg;
    giii_img_registry_init(&reg);
    CHECK(giii_img_find(&reg, "gray") != NULL && giii_img_find(&reg, "sobel") == NULL);
    giii_img_provider_t dup = *giii_img_find(&reg, "gray");
    CHECK(giii_img_register(&reg, &dup) == GIII_ERR_EXISTS);
}

/* Colour-detection sample logic, run against recorded frames on the host. */
static const char *colour_name(uint8_t bucket)
{
    return bucket == 255                ? "grey"
           : bucket < 2 || bucket == 11 ? "red"
           : bucket < 6                 ? "green"
                                        : "blue";
}

static void test_recorded_frames_drive_a_colour_game(void)
{
    setup();
    const giii_cam_mode_t m = k_qqvga;
    size_t fsz = (size_t)m.w * m.h * 2;
    size_t len = 11 + fsz * 3;
    uint8_t *rec = malloc(len);
    CHECK(giii_camrec_header(rec, len, m.w, m.h, m.fmt, 3) == 11);
    const uint16_t colours[3] = {0xF800, 0x07E0, 0x001F};
    for (int k = 0; k < 3; k++) {
        for (size_t i = 0; i < fsz / 2; i++) {
            rec[11 + fsz * k + i * 2] = (uint8_t)colours[k];
            rec[11 + fsz * k + i * 2 + 1] = (uint8_t)(colours[k] >> 8);
        }
    }
    char why[96];
    CHECK(giii_camera_open(&s_c, s_a, &m, 4, why, sizeof(why)) == GIII_OK);
    uint16_t frames = 0;
    CHECK(giii_camrec_replay(&s_c, rec, len, 0, 10, &frames) == GIII_OK && frames == 3);
    const char *seen[3] = {0};
    int k = 0;
    for (int i = 0; i < s_nev && k < 3; i++) {
        if (s_ev[i].ev != GIII_CAM_EV_FRAME) {
            continue;
        }
        const giii_frame_t *f = giii_camera_frame(&s_c, s_a, s_ev[i].frame);
        giii_image_t img = {(uint8_t *)(uintptr_t)f->data, f->w, f->h, f->stride, f->fmt};
        giii_img_rect_t centre = {f->w / 2 - 8, f->h / 2 - 8, 16, 16};
        giii_color_stats_t cs;
        CHECK(giii_img_color_stats(&img, &centre, &cs) == GIII_OK);
        seen[k++] = colour_name(cs.hue_bucket);
        giii_camera_release(&s_c, s_a, s_ev[i].frame);
    }
    CHECK(k == 3 && strcmp(seen[0], "red") == 0 && strcmp(seen[1], "green") == 0 &&
          strcmp(seen[2], "blue") == 0);
    rec[3] = 'X';
    CHECK(giii_camrec_replay(&s_c, rec, len, 0, 10, &frames) == GIII_ERR_CORRUPT);
    rec[3] = '1';
    CHECK(giii_camrec_replay(&s_c, rec, len - 1, 0, 10, &frames) == GIII_ERR_CORRUPT);
    free(rec);
}

int main(void)
{
    RUN(test_modes_and_offers);
    RUN(test_permission_and_exclusive_use);
    RUN(test_frames_backpressure_expiry);
    RUN(test_stops_and_reclaim);
    RUN(test_image_ops);
    RUN(test_recorded_frames_drive_a_colour_game);
    TEST_EXIT();
}
