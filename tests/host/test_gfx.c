#include "giii/gfx/cmd.h"
#include "giii/gfx/compositor.h"
#include "giii/gfx/display_fake.h"
#include "giii/gfx/font.h"
#include "giii_test.h"

#define W 320
#define H 240
static uint16_t fb[W * H];
static uint16_t app_px[W * H], sys_px[W * 20], band[W * 16];
static giii_display_fake_t disp;

static void test_primitives_clip_everything(void)
{
    static uint16_t px[16 * 8];
    giii_canvas_t c;
    CHECK(giii_canvas_init(&c, px, 16, 8, 16) == GIII_OK);
    giii_fill(&c, 1);
    giii_fill_rect(&c, (giii_rect_t){-5, -5, 8, 8}, 2);
    CHECK(px[0] == 2 && px[2 * 16 + 2] == 2 && px[3 * 16 + 3] == 1);
    giii_fill_rect(&c, (giii_rect_t){14, 6, 100, 100}, 3);
    CHECK(px[7 * 16 + 15] == 3);
    /* Hostile coordinates: nothing outside the buffer, no long loops. */
    giii_draw_line(&c, -30000, -30000, 30000, 30000, 4);
    giii_draw_line(&c, 0, 0, 100000, 5, 4);
    static const uint8_t bits[2] = {0xFF, 0xFF};
    giii_draw_bitmap1(&c, 65536 + 2, 2, bits, 8, 2, 5);
    giii_draw_bitmap1(&c, 2, -70000, bits, 8, 2, 5);
    uint8_t mask[4] = {255, 128, 0, 255};
    giii_blend_mask(&c, 15, 7, mask, 2, 2, 2, 6); /* only one pixel inside */
    CHECK(px[7 * 16 + 15] == 6);
    giii_canvas_set_clip(&c, (giii_rect_t){4, 4, 2, 2});
    giii_fill(&c, 7);
    CHECK(px[4 * 16 + 4] == 7 && px[3 * 16 + 4] != 7 && px[4 * 16 + 6] != 7);
    giii_canvas_t sub;
    CHECK(giii_canvas_sub(&sub, &c, (giii_rect_t){8, 0, 100, 100}) == GIII_OK);
    CHECK(sub.w == 8 && sub.h == 8);
    CHECK(giii_canvas_init(&c, px, 16, 8, 8) == GIII_ERR_INVALID_ARG); /* stride < w */
}

static void test_blit_and_key(void)
{
    static uint16_t a[8 * 8], b[4 * 4];
    giii_canvas_t dst, spr;
    giii_canvas_init(&dst, a, 8, 8, 8);
    giii_canvas_init(&spr, b, 4, 4, 4);
    giii_fill(&dst, 0);
    giii_fill(&spr, 9);
    b[0] = 0xF81F; /* magenta = transparent */
    giii_blit(&dst, 6, 6, &spr, (giii_rect_t){0, 0, 4, 4}, 0xF81F);
    CHECK(a[6 * 8 + 6] == 0 && a[6 * 8 + 7] == 9 && a[7 * 8 + 7] == 9);
    giii_blit(&dst, -2, -2, &spr, (giii_rect_t){0, 0, 4, 4}, -1); /* partly off-canvas */
    CHECK(a[0] == 9 && a[1 * 8 + 1] == 9 && a[2 * 8 + 2] == 0);
    CHECK(giii_blend(0x0000, 0xFFFF, 255) == 0xFFFF && giii_blend(0x0000, 0xFFFF, 0) == 0);
}

static void test_font_validation_and_utf8(void)
{
    const giii_font_t *f = giii_font_builtin();
    CHECK(f != NULL && f->height == 12 && f->count > 3000);
    giii_glyph_t g;
    CHECK(giii_font_glyph(f, 'A', &g) && g.advance == 6);
    CHECK(giii_font_glyph(f, 0x3042, &g) && g.advance == 12); /* あ */
    CHECK(giii_font_glyph(f, 0x8A2D, &g));                    /* 設 */
    CHECK(!giii_font_glyph(f, 0x1F600, &g));                  /* emoji: not in the font */
    /* Corrupt copies are rejected before any glyph is read. */
    static uint8_t copy[200000];
    memcpy(copy, f->data, f->len);
    giii_font_t bad;
    copy[16 + 8 * 10 + 4] = 0xFF; /* offset far beyond the bitmaps */
    copy[16 + 8 * 10 + 7] = 0x7F;
    CHECK(giii_font_load(&bad, copy, f->len) == GIII_ERR_CORRUPT);
    memcpy(copy, f->data, f->len);
    CHECK(giii_font_load(&bad, copy, f->len - 1) == GIII_ERR_CORRUPT);
    memcpy(copy + 16, f->data + 24, 8); /* table no longer sorted */
    CHECK(giii_font_load(&bad, copy, f->len) == GIII_ERR_CORRUPT);
    const char *s = "a\xE3\x81\x82\xC0\xAF\xED\xA0\x80z";
    const char *end = s + strlen(s);
    uint32_t want[] = {'a', 0x3042, 0xFFFD, 0xFFFD, 0xFFFD, 0xFFFD, 0xFFFD, 'z'};
    for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        uint32_t cp = giii_utf8_next(&s, end);
        if (cp != want[i]) {
            (void)fprintf(stderr, "utf8 #%zu: %x != %x\n", i, cp, want[i]);
            giii_test_failures++;
        }
    }
    CHECK(giii_utf8_next(&s, end) == 0);
    CHECK(giii_text_width(f, "AB", 2) == 12 && giii_text_width(f, "設定", 6) == 24);
    const giii_font_t *large = giii_font_builtin_large();
    CHECK(large != NULL && large->height == 16 && large->count > 3000);
    CHECK(giii_font_glyph(large, 'A', &g) && g.advance == 8);
    CHECK(giii_font_glyph(large, 0x3042, &g) && g.advance == 16);
    CHECK(giii_text_width(large, "AB", 2) == 16 && giii_text_width(large, "設定", 6) == 32);
}

static void test_text_wrap_japanese(void)
{
    static uint16_t px[60 * 60];
    giii_canvas_t c;
    giii_canvas_init(&c, px, 60, 60, 60);
    giii_fill(&c, 0);
    giii_text_style_t st = {.color = 0xFFFF, .wrap = true};
    /* 5 full-width chars fit in 60 px; "。" may not start a line. */
    const char *t = "設定を保存しました。";
    int h = giii_draw_text(&c, (giii_rect_t){0, 0, 60, 60}, &st, t, strlen(t));
    CHECK(h == 24); /* 2 lines: the period hangs on line 2, it does not get its own line */
    st.wrap = false;
    giii_fill(&c, 0);
    h = giii_draw_text(&c, (giii_rect_t){0, 0, 60, 60}, &st, "a\nb\nc", 5);
    CHECK(h == 36);
    giii_fill(&c, 0);
    st.wrap = true;
    h = giii_draw_text(&c, (giii_rect_t){0, 0, 60, 60}, &st, "hello world", 11);
    CHECK(h == 24); /* breaks at the space, not inside "world" */
}

static void test_compositor_layers_and_damage(void)
{
    giii_display_fake_init(&disp, fb, W, H);
    giii_comp_t comp;
    CHECK(giii_comp_init(&comp, &disp.disp, band, 16) == GIII_OK);
    comp.background = 0x0000;
    CHECK(giii_comp_compose(&comp) == W * H); /* first frame: everything */
    giii_canvas_t app, sys;
    giii_canvas_init(&app, app_px, W, H, W);
    giii_canvas_init(&sys, sys_px, W, 20, W);
    giii_fill(&app, 0x07E0);
    giii_fill(&sys, 0xF800);
    uint16_t a_id, s_id, x_id;
    CHECK(giii_comp_add(&comp, 3, GIII_LAYER_APP, &app, 0, 0, 127, -1, &a_id) == GIII_OK);
    CHECK(giii_comp_add(&comp, 3, GIII_LAYER_SYSTEM, &sys, 0, 0, 0, -1, &x_id) == GIII_ERR_DENIED);
    CHECK(giii_comp_add(&comp, GIII_OWNER_OS, GIII_LAYER_SYSTEM, &sys, 0, 0, -5, -1, &s_id) ==
          GIII_OK);
    giii_comp_compose(&comp);
    CHECK(fb[5 * W + 5] == 0xF800); /* OS overlay above an app with the highest z */
    CHECK(fb[100 * W + 5] == 0x07E0);
    /* A small change sends a small update, not the whole screen. */
    giii_fill_rect(&app, (giii_rect_t){100, 100, 10, 10}, 0x001F);
    CHECK(giii_comp_damage(&comp, 3, a_id, (giii_rect_t){100, 100, 10, 10}) == GIII_OK);
    CHECK(giii_comp_compose(&comp) == 100);
    CHECK(fb[105 * W + 105] == 0x001F);
    CHECK(giii_comp_damage(&comp, 4, a_id, (giii_rect_t){0, 0, 1, 1}) == GIII_ERR_NOT_FOUND);
    CHECK(giii_comp_compose(&comp) == 0); /* nothing dirty: nothing sent */
    /* App exit: its pixels disappear (no ghost) while the overlay stays. */
    CHECK(giii_comp_remove_owner(&comp, 3) == 1);
    giii_comp_compose(&comp);
    CHECK(fb[100 * W + 5] == 0x0000 && fb[5 * W + 5] == 0xF800);
    /* Many scattered damages collapse into a bounded number of regions. */
    for (int i = 0; i < 50; i++) {
        giii_comp_damage_screen(&comp, (giii_rect_t){(int16_t)(i * 6), (int16_t)(i * 4), 2, 2});
    }
    CHECK(comp.ndirty <= GIII_COMP_MAX_DIRTY);
    giii_comp_compose(&comp);
    CHECK(comp.stats.flush_errors == 0);
}

static void test_command_batch_is_validated(void)
{
    static uint16_t px[64 * 64], spx[8 * 8];
    giii_canvas_t c, spr;
    giii_canvas_init(&c, px, 64, 64, 64);
    giii_canvas_init(&spr, spx, 8, 8, 8);
    giii_fill(&spr, 0x1234);
    giii_cmd_ctx_t ctx = {.sprites = &spr, .sprite_count = 1};
    uint8_t buf[] = {
        0x01, 0x00, 0x00,                                   /* CLEAR 0 */
        0x02, 10,   0,    10, 0,  4,  0, 4,  0, 0xFF, 0xFF, /* FILL 10,10 4x4 */
        0x06, 0,    30,   0,  30, 0,  0, 0,  0, 0,    8,    0, 8, 0, 0xFF, 0xFF,
        0xFF, 0xFF,                                                             /* BLIT */
        0x05, 0,    0,    40, 0,  64, 0, 12, 0, 0xFF, 0xFF, 0, 2, 0, 'O',  'K', /* TEXT */
    };
    giii_cmd_result_t res;
    CHECK(giii_cmd_exec(&c, &ctx, buf, sizeof(buf), &res) == GIII_OK);
    CHECK(res.executed == 4 && px[11 * 64 + 11] == 0xFFFF && px[31 * 64 + 31] == 0x1234);
    CHECK(res.damage.w == 64);
    /* Truncated anywhere: error, never a read past the end. */
    for (size_t n = 1; n < sizeof(buf); n++) {
        giii_err_t err = giii_cmd_exec(&c, &ctx, buf, n, &res);
        bool on_boundary = n == 3 || n == 14 || n == 32;
        CHECK(on_boundary ? err == GIII_OK : err == GIII_ERR_CORRUPT);
    }
    uint8_t bad_op[] = {0x99};
    CHECK(giii_cmd_exec(&c, &ctx, bad_op, 1, &res) == GIII_ERR_INVALID_ARG);
    uint8_t bad_sprite[] = {0x06, 5, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0, 8, 0, 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(giii_cmd_exec(&c, &ctx, bad_sprite, sizeof(bad_sprite), &res) == GIII_ERR_STALE_HANDLE);
    uint8_t clip_then_fill[] = {0x07, 0, 0, 0, 0,  2, 0,  2, 0,    0x02,
                                0,    0, 0, 0, 64, 0, 64, 0, 0x34, 0x12};
    giii_fill(&c, 0);
    CHECK(giii_cmd_exec(&c, &ctx, clip_then_fill, sizeof(clip_then_fill), &res) == GIII_OK);
    CHECK(px[0] == 0x1234 && px[3] == 0 && c.clip.w == 64); /* clip restored after the batch */
    static uint8_t many[(GIII_CMD_MAX_PER_BATCH + 1) * 3];
    for (size_t i = 0; i < sizeof(many); i += 3) {
        many[i] = 0x01;
    }
    CHECK(giii_cmd_exec(&c, &ctx, many, sizeof(many), &res) == GIII_ERR_OVERFLOW);
}

static void test_render_sample_screen(void)
{
    giii_display_fake_init(&disp, fb, W, H);
    giii_comp_t comp;
    giii_comp_init(&comp, &disp.disp, band, 16);
    giii_canvas_t app;
    giii_canvas_init(&app, app_px, W, H, W);
    giii_fill(&app, giii_rgb(16, 24, 48));
    giii_fill_rect(&app, (giii_rect_t){0, 0, W, 20}, giii_rgb(40, 60, 120));
    giii_text_style_t st = {.color = 0xFFFF, .wrap = true, .line_gap = 2};
    const char *title = "GiiiCon OS  設定 / Settings";
    giii_draw_text(&app, (giii_rect_t){6, 4, W - 12, 14}, &st, title, strlen(title));
    const char *body = "SDカードが見つかりません。内蔵の復旧メニューから設定を初期化できます。"
                       " The SD card was not found; the built-in recovery menu still works.";
    giii_draw_text(&app, (giii_rect_t){10, 40, 300, 120}, &st, body, strlen(body));
    giii_draw_rect(&app, (giii_rect_t){8, 180, 140, 40}, 0xFFE0);
    giii_draw_text(&app, (giii_rect_t){18, 194, 120, 14}, &st, "HOMEへ戻る", 13);
    uint16_t id;
    giii_comp_add(&comp, 3, GIII_LAYER_APP, &app, 0, 0, 0, -1, &id);
    giii_comp_compose(&comp);
    CHECK(giii_display_fake_ppm(&disp, "gfx_sample.ppm") == GIII_OK);
    uint32_t h = 2166136261u; /* FNV-1a of the framebuffer: changes flag rendering changes */
    for (int i = 0; i < W * H; i++) {
        h = (h ^ fb[i]) * 16777619u;
    }
    (void)fprintf(stderr, "sample screen hash %08x\n", h);
}

int main(void)
{
    RUN(test_primitives_clip_everything);
    RUN(test_blit_and_key);
    RUN(test_font_validation_and_utf8);
    RUN(test_text_wrap_japanese);
    RUN(test_compositor_layers_and_damage);
    RUN(test_command_batch_is_validated);
    RUN(test_render_sample_screen);
    TEST_EXIT();
}
