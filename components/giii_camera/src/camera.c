#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/camera/camera.h"

static giii_err_t say(char *why, size_t len, giii_err_t err, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return err;
}

uint8_t giii_pix_bytes(uint8_t fmt)
{
    switch (fmt) {
    case GIII_PIX_RGB565:
    case GIII_PIX_YUV422:
        return 2;
    case GIII_PIX_GRAY8:
        return 1;
    default:
        return 0;
    }
}

/* GC0308 window sizes esp32-camera can set, up to VGA. */
static const struct {
    uint16_t w, h;
} k_sizes[] = {{160, 120}, {176, 144}, {240, 176}, {320, 240}, {640, 480}};

static void exit_hook(void *ctx, giii_owner_t owner)
{
    giii_camera_owner_exit(ctx, owner);
}

static void close_session(giii_camera_t *c, bool deliver, giii_err_t why);

static void revoke_hook(void *ctx, giii_owner_t owner, uint32_t perms)
{
    giii_camera_t *c = ctx;
    if ((perms & GIII_PERM_CAMERA) && c->open && c->owner == owner) {
        close_session(c, true, GIII_ERR_DENIED);
    }
}

static const giii_service_header_t k_ops = {.struct_size = sizeof(giii_service_header_t),
                                            .major = 1,
                                            .minor = 0,
                                            .maturity = GIII_MATURITY_EXPERIMENTAL};

giii_err_t giii_camera_init(giii_camera_t *c, const giii_camera_config_t *cfg)
{
    if (c == NULL || cfg == NULL || cfg->backend.start == NULL || cfg->backend.release == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(c, 0, sizeof(*c));
    c->be = cfg->backend;
    c->sup = cfg->sup;
    c->deliver = cfg->deliver;
    c->indicator = cfg->indicator;
    c->free_psram = cfg->free_psram;
    c->ctx = cfg->ctx;
    c->owner = GIII_OWNER_NONE;
    c->foreground = GIII_OWNER_NONE;
    c->hold_us = 500000;
    c->next_id = 1;
    /* Design values until measured on hardware (#15 acceptance): conservative under load. */
    const giii_cam_offer_t offers[] = {
        {640, 480, 10, 0, false},
        {320, 240, 15, 0, false},
        {320, 240, 10, GIII_LOAD_WIFI, false},
        {320, 240, 10, GIII_LOAD_RECORDING, false},
        {320, 240, 10, GIII_LOAD_SD, false},
        {160, 120, 15, GIII_LOAD_WIFI | GIII_LOAD_RECORDING | GIII_LOAD_SD, false},
    };
    memcpy(c->offers, offers, sizeof(offers));
    c->noffers = (uint8_t)(sizeof(offers) / sizeof(offers[0]));
    return GIII_OK;
}

giii_err_t giii_camera_attach(giii_camera_t *c)
{
    if (c->sup == NULL) {
        return GIII_ERR_STATE;
    }
    giii_service_desc_t d = {.name = "giii.camera",
                             .ops = &k_ops,
                             .on_owner_exit = exit_hook,
                             .on_permission_revoked = revoke_hook,
                             .ctx = c};
    return giii_registry_add(&c->sup->services, &d);
}

size_t giii_camera_modes(const giii_camera_t *c, giii_cam_mode_t *out, size_t max)
{
    (void)c;
    static const uint8_t fmts[] = {GIII_PIX_RGB565, GIII_PIX_GRAY8, GIII_PIX_YUV422};
    size_t n = 0;
    for (size_t f = 0; f < sizeof(fmts); f++) {
        for (size_t s = 0; s < sizeof(k_sizes) / sizeof(k_sizes[0]) && n < max; s++) {
            out[n++] = (giii_cam_mode_t){k_sizes[s].w, k_sizes[s].h, fmts[f],
                                         (uint8_t)(k_sizes[s].w > 320 ? 10 : 15)};
        }
    }
    return n;
}

giii_err_t giii_camera_check(const giii_camera_t *c, const giii_cam_mode_t *m, uint8_t buffers,
                             char *why, size_t why_len)
{
    if (m == NULL) {
        return say(why, why_len, GIII_ERR_INVALID_ARG, "no mode");
    }
    if (m->fmt == GIII_PIX_JPEG) {
        return say(why, why_len, GIII_ERR_UNSUPPORTED,
                   "the GC0308 has no JPEG output; capture RGB565 and compress in software");
    }
    uint8_t bpp = giii_pix_bytes(m->fmt);
    if (bpp == 0) {
        return say(why, why_len, GIII_ERR_INVALID_ARG, "unknown pixel format");
    }
    bool size_ok = false;
    for (size_t s = 0; s < sizeof(k_sizes) / sizeof(k_sizes[0]); s++) {
        size_ok = size_ok || (k_sizes[s].w == m->w && k_sizes[s].h == m->h);
    }
    if (!size_ok) {
        return say(why, why_len, GIII_ERR_UNSUPPORTED,
                   "%ux%u is not a GC0308 frame size (160x120 .. 640x480)", m->w, m->h);
    }
    if (buffers < 2 || buffers > GIII_CAM_MAX_HELD) {
        return say(why, why_len, GIII_ERR_INVALID_ARG, "2..%d frame buffers", GIII_CAM_MAX_HELD);
    }
    if (m->fps == 0 || m->fps > 30) {
        return say(why, why_len, GIII_ERR_INVALID_ARG, "frame rate 1..30");
    }
    uint32_t need = (uint32_t)m->w * m->h * bpp * buffers;
    if (c->free_psram != NULL) {
        uint32_t avail = c->free_psram(c->ctx) / 2; /* never more than half of what is free */
        if (need > avail) {
            return say(why, why_len, GIII_ERR_NO_MEM,
                       "%u frame buffers of %ux%u need %u KB; %u KB can be spared now", buffers,
                       m->w, m->h, (unsigned)(need / 1024), (unsigned)(avail / 1024));
        }
    }
    for (uint8_t i = 0; i < c->noffers; i++) {
        const giii_cam_offer_t *o = &c->offers[i];
        if ((o->loads & c->load) == c->load && m->w <= o->max_w && m->h <= o->max_h &&
            m->fps <= o->max_fps) {
            return GIII_OK;
        }
    }
    return say(why, why_len, GIII_ERR_UNSUPPORTED,
               "%ux%u at %u fps is not offered while %s%s%s is running", m->w, m->h, m->fps,
               (c->load & GIII_LOAD_WIFI) ? "Wi-Fi " : "",
               (c->load & GIII_LOAD_RECORDING) ? "recording " : "",
               (c->load & GIII_LOAD_SD) ? "SD streaming" : (c->load == 0 ? "nothing else" : ""));
}

void giii_camera_set_load(giii_camera_t *c, uint8_t load)
{
    c->load = load;
}

bool giii_camera_in_use(const giii_camera_t *c)
{
    return c->open;
}

static void emit(giii_camera_t *c, uint8_t ev, uint16_t frame, int32_t value, giii_err_t err)
{
    if (c->deliver != NULL && c->owner != GIII_OWNER_NONE) {
        c->deliver(c->ctx, c->owner, ev, frame, value, err);
    }
}

static void close_session(giii_camera_t *c, bool deliver, giii_err_t why)
{
    if (!c->open) {
        return;
    }
    for (int i = 0; i < GIII_CAM_MAX_HELD; i++) {
        if (c->held[i].used) {
            c->be.release(c->be.ctx, c->held[i].f.be_ref);
            c->held[i].used = false;
        }
    }
    if (c->be.stop != NULL) {
        c->be.stop(c->be.ctx);
    }
    if (deliver) {
        emit(c, GIII_CAM_EV_STOPPED, 0, 0, why);
    }
    c->open = false;
    c->owner = GIII_OWNER_NONE;
    if (c->indicator != NULL) {
        c->indicator(c->ctx, false);
    }
}

giii_err_t giii_camera_open(giii_camera_t *c, giii_owner_t owner, const giii_cam_mode_t *m,
                            uint8_t buffers, char *why, size_t why_len)
{
    if (c->sup == NULL || !giii_sup_has_perm(c->sup, owner, GIII_PERM_CAMERA)) {
        return say(why, why_len, GIII_ERR_DENIED, "camera permission is not granted");
    }
    if (c->foreground != GIII_OWNER_NONE && owner != c->foreground) {
        return say(why, why_len, GIII_ERR_DENIED, "only the foreground app can use the camera");
    }
    if (c->open) {
        return say(why, why_len, GIII_ERR_BUSY,
                   c->owner == owner ? "the camera is already open"
                                     : "another app is using the camera");
    }
    giii_err_t err = giii_camera_check(c, m, buffers, why, why_len);
    if (err != GIII_OK) {
        return err;
    }
    err = c->be.start(c->be.ctx, m, buffers);
    if (err != GIII_OK) {
        return say(why, why_len, err, "the camera did not start (try again)");
    }
    c->open = true;
    c->owner = owner;
    c->mode = *m;
    c->buffers = buffers;
    c->pending_drop = 0;
    if (c->indicator != NULL) {
        c->indicator(c->ctx, true);
    }
    return GIII_OK;
}

giii_err_t giii_camera_close(giii_camera_t *c, giii_owner_t owner)
{
    if (!c->open || c->owner != owner) {
        return GIII_ERR_STATE;
    }
    close_session(c, false, GIII_OK);
    return GIII_OK;
}

void giii_camera_set_foreground(giii_camera_t *c, giii_owner_t owner)
{
    c->foreground = owner;
    if (c->open && c->owner != owner) {
        close_session(c, true, GIII_ERR_STATE); /* no camera from the background */
    }
}

void giii_camera_owner_exit(giii_camera_t *c, giii_owner_t owner)
{
    if (c->open && c->owner == owner) {
        close_session(c, false, GIII_OK);
    }
}

void giii_camera_error(giii_camera_t *c, giii_err_t err)
{
    close_session(c, true, err);
}

static giii_cam_held_t *held_of(giii_camera_t *c, giii_owner_t owner, uint16_t id)
{
    if (!c->open || c->owner != owner || id == 0) {
        return NULL;
    }
    for (int i = 0; i < GIII_CAM_MAX_HELD; i++) {
        if (c->held[i].used && c->held[i].id == id) {
            return &c->held[i];
        }
    }
    return NULL;
}

void giii_camera_frame_in(giii_camera_t *c, const giii_frame_t *f, int64_t now_us)
{
    if (!c->open) {
        c->be.release(c->be.ctx, f->be_ref);
        return;
    }
    uint8_t bpp = giii_pix_bytes(c->mode.fmt);
    if (f->fmt != c->mode.fmt || f->w != c->mode.w || f->h != c->mode.h || f->data == NULL ||
        f->stride < (uint32_t)f->w * bpp || f->len < (size_t)f->stride * f->h) {
        c->invalid++; /* a malformed frame never reaches the app */
        c->be.release(c->be.ctx, f->be_ref);
        return;
    }
    int held = 0;
    giii_cam_held_t *slot = NULL;
    for (int i = 0; i < GIII_CAM_MAX_HELD; i++) {
        if (c->held[i].used) {
            held++;
        } else if (slot == NULL) {
            slot = &c->held[i];
        }
    }
    /* the app may hold all but one buffer: the sensor always keeps one to fill */
    if (held >= c->buffers - 1 || slot == NULL) {
        c->dropped++;
        c->pending_drop++;
        c->be.release(c->be.ctx, f->be_ref);
        if (c->pending_drop == 1) {
            emit(c, GIII_CAM_EV_DROPPED, 0, 1, GIII_OK);
        }
        return;
    }
    if (c->pending_drop > 1) {
        emit(c, GIII_CAM_EV_DROPPED, 0, (int32_t)c->pending_drop, GIII_OK);
    }
    c->pending_drop = 0;
    slot->used = true;
    slot->id = c->next_id++;
    if (c->next_id == 0) {
        c->next_id = 1;
    }
    slot->deadline_us = now_us + c->hold_us;
    slot->f = *f;
    c->frames++;
    emit(c, GIII_CAM_EV_FRAME, slot->id, (int32_t)f->seq, GIII_OK);
}

const giii_frame_t *giii_camera_frame(const giii_camera_t *c, giii_owner_t owner, uint16_t id)
{
    giii_cam_held_t *h = held_of((giii_camera_t *)c, owner, id);
    return h != NULL ? &h->f : NULL;
}

giii_err_t giii_camera_copy(giii_camera_t *c, giii_owner_t owner, uint16_t id,
                            const giii_img_rect_t *r, uint8_t fmt, uint8_t *dst, size_t cap,
                            size_t *out_len)
{
    giii_cam_held_t *h = held_of(c, owner, id);
    if (h == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    const giii_frame_t *f = &h->f;
    giii_img_rect_t full = {0, 0, f->w, f->h};
    if (r == NULL) {
        r = &full;
    }
    if (r->w == 0 || r->h == 0 || (uint32_t)r->x + r->w > f->w || (uint32_t)r->y + r->h > f->h) {
        return GIII_ERR_INVALID_ARG;
    }
    if (fmt != f->fmt && !(f->fmt == GIII_PIX_RGB565 && fmt == GIII_PIX_GRAY8)) {
        return GIII_ERR_UNSUPPORTED;
    }
    uint8_t sb = giii_pix_bytes(f->fmt);
    uint8_t db = giii_pix_bytes(fmt);
    size_t need = (size_t)r->w * r->h * db;
    if (dst == NULL || cap < need) {
        return GIII_ERR_OVERFLOW;
    }
    for (uint16_t y = 0; y < r->h; y++) {
        const uint8_t *row = f->data + (size_t)(r->y + y) * f->stride + (size_t)r->x * sb;
        uint8_t *out = dst + (size_t)y * r->w * db;
        if (fmt == f->fmt) {
            memcpy(out, row, (size_t)r->w * sb);
            continue;
        }
        for (uint16_t x = 0; x < r->w; x++) {
            uint16_t p = (uint16_t)(row[(size_t)x * 2] | (row[(size_t)x * 2 + 1] << 8));
            uint32_t rr = ((p >> 11) & 0x1F) * 255 / 31;
            uint32_t gg = ((p >> 5) & 0x3F) * 255 / 63;
            uint32_t bb = (p & 0x1F) * 255 / 31;
            out[x] = (uint8_t)((77 * rr + 150 * gg + 29 * bb) >> 8);
        }
    }
    if (out_len != NULL) {
        *out_len = need;
    }
    return GIII_OK;
}

giii_err_t giii_camera_release(giii_camera_t *c, giii_owner_t owner, uint16_t id)
{
    giii_cam_held_t *h = held_of(c, owner, id);
    if (h == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    c->be.release(c->be.ctx, h->f.be_ref);
    h->used = false;
    return GIII_OK;
}

void giii_camera_tick(giii_camera_t *c, int64_t now_us)
{
    for (int i = 0; i < GIII_CAM_MAX_HELD; i++) {
        giii_cam_held_t *h = &c->held[i];
        if (h->used && now_us >= h->deadline_us) {
            uint16_t id = h->id;
            c->be.release(c->be.ctx, h->f.be_ref);
            h->used = false;
            c->expired++;
            emit(c, GIII_CAM_EV_EXPIRED, id, 0, GIII_OK);
        }
    }
}

/* --- recordings -------------------------------------------------------------------------- */

#define REC_HDR 11

size_t giii_camrec_header(uint8_t *out, size_t cap, uint16_t w, uint16_t h, uint8_t fmt,
                          uint16_t count)
{
    if (cap < REC_HDR) {
        return 0;
    }
    static const uint8_t magic[4] = {'G', 'C', 'F', '1'};
    memcpy(out, magic, sizeof(magic));
    out[4] = (uint8_t)w;
    out[5] = (uint8_t)(w >> 8);
    out[6] = (uint8_t)h;
    out[7] = (uint8_t)(h >> 8);
    out[8] = fmt;
    out[9] = (uint8_t)count;
    out[10] = (uint8_t)(count >> 8);
    return REC_HDR;
}

giii_err_t giii_camrec_replay(giii_camera_t *c, const uint8_t *rec, size_t len, int64_t t0_us,
                              uint8_t fps, uint16_t *frames)
{
    if (len < REC_HDR || memcmp(rec, "GCF1", 4) != 0 || fps == 0) {
        return GIII_ERR_CORRUPT;
    }
    uint16_t w = (uint16_t)(rec[4] | (rec[5] << 8));
    uint16_t h = (uint16_t)(rec[6] | (rec[7] << 8));
    uint8_t fmt = rec[8];
    uint16_t count = (uint16_t)(rec[9] | (rec[10] << 8));
    uint8_t bpp = giii_pix_bytes(fmt);
    size_t fsz = (size_t)w * h * bpp;
    if (bpp == 0 || w == 0 || h == 0 || len != REC_HDR + fsz * count) {
        return GIII_ERR_CORRUPT;
    }
    for (uint16_t i = 0; i < count; i++) {
        giii_frame_t f = {.data = rec + REC_HDR + fsz * i,
                          .len = fsz,
                          .w = w,
                          .h = h,
                          .stride = (uint16_t)(w * bpp),
                          .fmt = fmt,
                          .t_us = t0_us + (int64_t)i * 1000000 / fps,
                          .seq = i};
        giii_camera_frame_in(c, &f, f.t_us);
    }
    if (frames != NULL) {
        *frames = count;
    }
    return GIII_OK;
}
