#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/audio/service.h"

static void lock(giii_audio_t *a)
{
    if (a->cfg.lock != NULL) {
        a->cfg.lock(a->cfg.ctx);
    }
}

static void unlock(giii_audio_t *a)
{
    if (a->cfg.unlock != NULL) {
        a->cfg.unlock(a->cfg.ctx);
    }
}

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

/* Without a supervisor nothing is granted: recording must never be the default. */
static bool has_perm(const giii_audio_t *a, giii_owner_t owner, uint32_t perm)
{
    return a->sup != NULL && giii_sup_has_perm(a->sup, owner, perm);
}

static void on_exit_hook(void *ctx, giii_owner_t owner)
{
    giii_audio_owner_exit(ctx, owner);
}

static void on_revoke_hook(void *ctx, giii_owner_t owner, uint32_t perms)
{
    giii_audio_permission_revoked(ctx, owner, perms);
}

giii_err_t giii_audio_init(giii_audio_t *a, const giii_audio_config_t *cfg)
{
    if (a == NULL || cfg == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(a, 0, sizeof(*a));
    a->cfg = *cfg;
    if (a->cfg.max_voices == 0) {
        a->cfg.max_voices = 16;
    }
    if (a->cfg.budget == 0) {
        a->cfg.budget = 40;
    }
    if (a->cfg.out_channels == 0) {
        a->cfg.out_channels = 1;
    }
    if (a->cfg.volume_limit_q15 <= 0 || a->cfg.volume_limit_q15 > GIII_Q15_ONE) {
        a->cfg.volume_limit_q15 = GIII_Q15_ONE;
    }
    if (a->cfg.ramp_ms == 0) {
        a->cfg.ramp_ms = 10;
    }
    if (a->cfg.output_idle_off_us <= 0) {
        a->cfg.output_idle_off_us = 2000000;
    }
    giii_err_t err =
        giii_mix_init(&a->mix, cfg->rate, a->cfg.out_channels, a->cfg.max_voices, a->cfg.budget);
    if (err == GIII_OK) {
        err = giii_capture_init(&a->cap, cfg->rate);
    }
    if (err != GIII_OK) {
        return err;
    }
    giii_mix_limit(&a->mix, a->cfg.volume_limit_q15);
    a->foreground = GIII_OWNER_NONE;
    giii_audio_add_provider(a, &giii_provider_wav);
    giii_audio_add_provider(a, &giii_provider_resample_linear);
    giii_audio_add_provider(a, &giii_provider_vad_energy);
    a->ops.hdr = (giii_service_header_t){.struct_size = sizeof(a->ops),
                                         .major = 1,
                                         .minor = 0,
                                         .maturity = GIII_MATURITY_EXPERIMENTAL};
    return GIII_OK;
}

giii_err_t giii_audio_attach(giii_audio_t *a, giii_supervisor_t *sup)
{
    a->sup = sup;
    giii_service_desc_t d = {.name = "giii.audio",
                             .ops = &a->ops.hdr,
                             .on_owner_exit = on_exit_hook,
                             .on_permission_revoked = on_revoke_hook,
                             .ctx = a};
    return giii_registry_add(&sup->services, &d);
}

/* --- output --------------------------------------------------------------------- */

static giii_err_t ensure_output(giii_audio_t *a)
{
    if (!a->out_powered) {
        if (a->cfg.output_power != NULL && a->cfg.output_power(a->cfg.ctx, true) != GIII_OK) {
            return GIII_ERR_UNAVAILABLE;
        }
        a->out_powered = true;
        a->stats.power_cycles++;
    }
    if (!a->mix.output_on) {
        giii_mix_output(&a->mix, true, a->cfg.ramp_ms);
    }
    a->silent_since_us = 0;
    return GIII_OK;
}

static bool may_play(const giii_audio_t *a, giii_owner_t owner)
{
    return a->foreground == GIII_OWNER_NONE || owner == a->foreground || owner == GIII_OWNER_OS ||
           has_perm(a, owner, GIII_PERM_BACKGROUND);
}

uint16_t giii_audio_capacity(const giii_audio_t *a, giii_voice_kind_t kind, uint32_t rate)
{
    return giii_mix_capacity(&a->mix, kind, rate);
}

giii_err_t giii_audio_play_sample(giii_audio_t *a, giii_owner_t owner, uint8_t category,
                                  const int16_t *pcm, uint32_t frames, uint32_t rate,
                                  uint8_t channels, bool loop, giii_voice_id_t *out)
{
    if (!may_play(a, owner)) {
        return GIII_ERR_DENIED;
    }
    giii_err_t err = ensure_output(a);
    if (err == GIII_OK) {
        lock(a);
        err = giii_mix_sample(&a->mix, owner, category, pcm, frames, rate, channels, loop, out);
        unlock(a);
    }
    return err;
}

giii_err_t giii_audio_open_stream(giii_audio_t *a, giii_owner_t owner, uint8_t category,
                                  uint32_t rate, uint8_t channels, giii_aring_t *ring,
                                  giii_voice_id_t *out)
{
    if (!may_play(a, owner)) {
        return GIII_ERR_DENIED;
    }
    giii_err_t err = ensure_output(a);
    if (err == GIII_OK) {
        lock(a);
        err = giii_mix_stream(&a->mix, owner, category, rate, channels, ring, out);
        unlock(a);
    }
    return err;
}

giii_err_t giii_audio_note(giii_audio_t *a, giii_owner_t owner, uint8_t category, uint8_t wave,
                           uint32_t freq_mhz, const giii_adsr_t *env, giii_voice_id_t *out)
{
    if (!may_play(a, owner)) {
        return GIII_ERR_DENIED;
    }
    giii_err_t err = ensure_output(a);
    if (err == GIII_OK) {
        lock(a);
        err = giii_mix_synth(&a->mix, owner, category, wave, freq_mhz, env, out);
        unlock(a);
    }
    return err;
}

static giii_err_t owned(const giii_audio_t *a, giii_owner_t owner, giii_voice_id_t id)
{
    const giii_voice_t *v = giii_mix_voice(&a->mix, id);
    if (v == NULL) {
        return GIII_ERR_STALE_HANDLE;
    }
    return v->owner == owner ? GIII_OK : GIII_ERR_DENIED;
}

giii_err_t giii_audio_voice_gain(giii_audio_t *a, giii_owner_t owner, giii_voice_id_t id,
                                 int32_t gain_q15, uint32_t fade_ms)
{
    lock(a);
    giii_err_t err = owned(a, owner, id);
    if (err == GIII_OK) {
        err = giii_mix_gain(&a->mix, id, gain_q15, fade_ms);
    }
    unlock(a);
    return err;
}

giii_err_t giii_audio_voice_stop(giii_audio_t *a, giii_owner_t owner, giii_voice_id_t id,
                                 uint32_t fade_ms)
{
    lock(a);
    giii_err_t err = owned(a, owner, id);
    if (err == GIII_OK) {
        err = giii_mix_stop(&a->mix, id, fade_ms);
    }
    unlock(a);
    return err;
}

giii_err_t giii_audio_note_off(giii_audio_t *a, giii_owner_t owner, giii_voice_id_t id)
{
    lock(a);
    giii_err_t err = owned(a, owner, id);
    if (err == GIII_OK) {
        err = giii_mix_note_off(&a->mix, id);
    }
    unlock(a);
    return err;
}

giii_err_t giii_audio_stream_end(giii_audio_t *a, giii_owner_t owner, giii_voice_id_t id)
{
    lock(a);
    giii_err_t err = owned(a, owner, id);
    if (err == GIII_OK) {
        err = giii_mix_stream_end(&a->mix, id);
    }
    unlock(a);
    return err;
}

void giii_audio_volume(giii_audio_t *a, int32_t master_q15)
{
    lock(a);
    giii_mix_master(&a->mix, master_q15); /* still capped by the configured limit */
    unlock(a);
}

giii_err_t giii_audio_focus(giii_audio_t *a, giii_owner_t owner, giii_audio_focus_t mode)
{
    if (mode != GIII_FOCUS_DUCK && mode != GIII_FOCUS_EXCLUSIVE) {
        return GIII_ERR_INVALID_ARG;
    }
    lock(a);
    giii_mix_focus(&a->mix, owner, mode == GIII_FOCUS_DUCK ? GIII_Q15_ONE / 4 : 0);
    unlock(a);
    return GIII_OK;
}

void giii_audio_focus_release(giii_audio_t *a, giii_owner_t owner)
{
    lock(a);
    if (a->mix.focus_owner == owner) {
        giii_mix_focus(&a->mix, GIII_OWNER_NONE, GIII_Q15_ONE);
    }
    unlock(a);
}

/* --- input ---------------------------------------------------------------------- */

static void update_input(giii_audio_t *a)
{
    bool any = giii_capture_any(&a->cap);
    if (any != a->mic_shown) {
        a->mic_shown = any;
        if (a->cfg.mic_indicator != NULL) {
            a->cfg.mic_indicator(a->cfg.ctx, any);
        }
    }
    if (!any && a->in_powered) {
        if (a->cfg.input_power != NULL) {
            (void)a->cfg.input_power(a->cfg.ctx, false);
        }
        a->in_powered = false;
    }
}

static void close_session(giii_audio_t *a, int s)
{
    lock(a);
    giii_capture_close(&a->cap, a->sessions[s].client);
    unlock(a);
    memset(&a->sessions[s], 0, sizeof(a->sessions[s]));
}

giii_err_t giii_audio_capture_open(giii_audio_t *a, giii_owner_t owner, uint8_t mode, uint32_t rate,
                                   giii_aring_t *ring, uint8_t flags, int *out_session, char *why,
                                   size_t why_len)
{
    if (!has_perm(a, owner, GIII_PERM_MICROPHONE)) {
        return say(why, why_len, GIII_ERR_DENIED, "microphone permission is not granted");
    }
    if ((flags & GIII_CAPTURE_BACKGROUND) && !has_perm(a, owner, GIII_PERM_BACKGROUND)) {
        return say(why, why_len, GIII_ERR_DENIED,
                   "recording in the background needs the background permission");
    }
    if (flags & (uint8_t) ~(GIII_CAPTURE_BACKGROUND | GIII_CAPTURE_SCREEN_OFF)) {
        return say(why, why_len, GIII_ERR_INVALID_ARG, "unknown capture flags");
    }
    if (a->screen_off && !(flags & GIII_CAPTURE_SCREEN_OFF)) {
        return say(why, why_len, GIII_ERR_STATE, "the screen is off");
    }
    if (a->foreground != GIII_OWNER_NONE && owner != a->foreground &&
        !(flags & GIII_CAPTURE_BACKGROUND)) {
        return say(why, why_len, GIII_ERR_DENIED, "only the foreground app may start recording");
    }
    int s = -1;
    for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
        if (!a->sessions[i].used) {
            s = i;
            break;
        }
    }
    if (s < 0) {
        return say(why, why_len, GIII_ERR_BUSY, "too many recordings");
    }
    if (!a->in_powered) {
        if (a->cfg.input_power != NULL && a->cfg.input_power(a->cfg.ctx, true) != GIII_OK) {
            return say(why, why_len, GIII_ERR_UNAVAILABLE, "microphone ADC is not available");
        }
        a->in_powered = true;
    }
    int client = -1;
    lock(a);
    giii_err_t err = giii_capture_open(&a->cap, owner, mode, rate, ring, &client, why, why_len);
    unlock(a);
    if (err != GIII_OK) {
        update_input(a);
        return err;
    }
    a->sessions[s] =
        (giii_audio_session_t){.used = true, .owner = owner, .flags = flags, .client = client};
    if (out_session != NULL) {
        *out_session = s;
    }
    update_input(a);
    return GIII_OK;
}

giii_err_t giii_audio_capture_close(giii_audio_t *a, giii_owner_t owner, int session)
{
    if (session < 0 || session >= GIII_CAPTURE_MAX_CLIENTS || !a->sessions[session].used) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (a->sessions[session].owner != owner) {
        return GIII_ERR_DENIED;
    }
    close_session(a, session);
    update_input(a);
    return GIII_OK;
}

const giii_capture_client_t *giii_audio_capture_info(const giii_audio_t *a, int session)
{
    if (session < 0 || session >= GIII_CAPTURE_MAX_CLIENTS || !a->sessions[session].used) {
        return NULL;
    }
    return giii_capture_client(&a->cap, a->sessions[session].client);
}

bool giii_audio_mic_in_use(const giii_audio_t *a)
{
    return giii_capture_any(&a->cap);
}

void giii_audio_screen(giii_audio_t *a, bool off)
{
    a->screen_off = off;
    if (off) {
        for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
            if (a->sessions[i].used && !(a->sessions[i].flags & GIII_CAPTURE_SCREEN_OFF)) {
                close_session(a, i);
                a->stats.captures_stopped_screen++;
            }
        }
        update_input(a);
    }
}

void giii_audio_set_foreground(giii_audio_t *a, giii_owner_t owner)
{
    a->foreground = owner;
    lock(a);
    for (uint8_t i = 0; i < a->mix.max_voices; i++) {
        giii_voice_t *v = &a->mix.v[i];
        if (v->used) {
            v->paused = !may_play(a, v->owner);
        }
    }
    unlock(a);
    for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
        giii_audio_session_t *s = &a->sessions[i];
        if (s->used && s->owner != owner && !(s->flags & GIII_CAPTURE_BACKGROUND)) {
            close_session(a, i); /* recording in the background was not asked for */
        }
    }
    update_input(a);
}

/* --- lifecycle -------------------------------------------------------------------- */

void giii_audio_owner_exit(giii_audio_t *a, giii_owner_t owner)
{
    lock(a);
    a->stats.voices_reclaimed += giii_mix_stop_owner(&a->mix, owner);
    unlock(a);
    for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
        if (a->sessions[i].used && a->sessions[i].owner == owner) {
            close_session(a, i);
            a->stats.captures_stopped_exit++;
        }
    }
    update_input(a);
}

void giii_audio_permission_revoked(giii_audio_t *a, giii_owner_t owner, uint32_t perms)
{
    for (int i = 0; i < GIII_CAPTURE_MAX_CLIENTS; i++) {
        giii_audio_session_t *s = &a->sessions[i];
        if (!s->used || s->owner != owner) {
            continue;
        }
        if ((perms & GIII_PERM_MICROPHONE) ||
            ((perms & GIII_PERM_BACKGROUND) && owner != a->foreground)) {
            close_session(a, i);
            a->stats.captures_stopped_revoke++;
        }
    }
    if (perms & GIII_PERM_BACKGROUND) {
        giii_audio_set_foreground(a, a->foreground); /* re-evaluates background voices */
    }
    update_input(a);
}

/* --- formats / providers ------------------------------------------------------------ */

static const uint32_t k_source_rates[] = {8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000};

void giii_audio_formats(const giii_audio_t *a, giii_audio_formats_t *out)
{
    memset(out, 0, sizeof(*out));
    out->out_rate = a->mix.rate;
    out->out_channels = a->mix.out_channels;
    out->out_bits = 16;
    memcpy(out->source_rates, k_source_rates, sizeof(k_source_rates));
    out->nsource_rates = (uint8_t)(sizeof(k_source_rates) / sizeof(k_source_rates[0]));
    out->source_channels_max = 2;
    out->in_hw_rate = a->cap.rate;
    out->in_bits = 16;
    out->mics = GIII_CAPTURE_MICS;
    for (uint32_t d = 1; d <= 8 && out->nin_rates < 8; d++) {
        if (a->cap.rate % d == 0) {
            out->in_rates[out->nin_rates++] = a->cap.rate / d;
        }
    }
    out->full_duplex = true;
    out->full_duplex_measured = false;
    out->echo_cancel = giii_audio_find_provider(a, GIII_PROV_ECHO_CANCEL, NULL) != NULL;
}

giii_err_t giii_audio_check_format(const giii_audio_t *a, int dir, uint32_t rate, uint8_t channels,
                                   uint8_t bits, char *why, size_t why_len)
{
    if (bits != 16) {
        return say(why, why_len, GIII_ERR_UNSUPPORTED, "only 16-bit PCM is supported");
    }
    if (channels < 1 || channels > 2) {
        return say(why, why_len, GIII_ERR_UNSUPPORTED, "1 or 2 channels only");
    }
    if (dir == 0) {
        if (rate < 4000 || rate > 96000) {
            return say(why, why_len, GIII_ERR_UNSUPPORTED, "source rate must be 4..96 kHz");
        }
        return GIII_OK;
    }
    if (rate == 0 || rate > a->cap.rate || a->cap.rate % rate != 0 || a->cap.rate / rate > 8) {
        return say(why, why_len, GIII_ERR_UNSUPPORTED,
                   "capture runs at %u Hz; use %u Hz divided by 1..8", (unsigned)a->cap.rate,
                   (unsigned)a->cap.rate);
    }
    return GIII_OK;
}

giii_err_t giii_audio_add_provider(giii_audio_t *a, const giii_audio_provider_t *p)
{
    if (p == NULL || p->name == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    if (giii_audio_find_provider(a, p->kind, p->name) != NULL) {
        return GIII_ERR_EXISTS;
    }
    if (a->nproviders >= GIII_AUDIO_MAX_PROVIDERS) {
        return GIII_ERR_NO_SPACE;
    }
    a->providers[a->nproviders++] = p;
    return GIII_OK;
}

const giii_audio_provider_t *giii_audio_find_provider(const giii_audio_t *a, uint8_t kind,
                                                      const char *name)
{
    for (uint8_t i = 0; i < a->nproviders; i++) {
        const giii_audio_provider_t *p = a->providers[i];
        if (p->kind == kind && (name == NULL || strcmp(p->name, name) == 0)) {
            return p;
        }
    }
    return NULL;
}

/* --- real time / housekeeping ------------------------------------------------------------ */

void giii_audio_render(giii_audio_t *a, int16_t *out, uint32_t frames)
{
    lock(a);
    giii_mix_render(&a->mix, out, frames);
    unlock(a);
}

void giii_audio_capture_feed(giii_audio_t *a, const int16_t *frames, uint32_t n,
                             uint32_t lost_before, int64_t t_us)
{
    lock(a);
    giii_capture_feed(&a->cap, frames, n, lost_before, t_us);
    unlock(a);
}

void giii_audio_tick(giii_audio_t *a, int64_t now)
{
    bool any = false;
    for (uint8_t i = 0; i < a->mix.max_voices; i++) {
        any = any || (a->mix.v[i].used && !a->mix.v[i].paused);
    }
    if (any) {
        a->silent_since_us = 0;
        return;
    }
    if (a->mix.output_on) {
        lock(a);
        giii_mix_output(&a->mix, false, a->cfg.ramp_ms); /* ramp down before cutting power */
        unlock(a);
    }
    if (a->out_powered && giii_mix_output_idle(&a->mix)) {
        if (a->silent_since_us == 0) {
            a->silent_since_us = now;
        } else if (now - a->silent_since_us >= a->cfg.output_idle_off_us) {
            if (a->cfg.output_power != NULL) {
                (void)a->cfg.output_power(a->cfg.ctx, false);
            }
            a->out_powered = false;
            a->silent_since_us = 0;
        }
    }
}
