#include "giii/core/supervisor.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/sdk.h"

static const char *const STATE_NAMES[GIII_APP_STATE_COUNT] = {
    "installed", "starting", "foreground", "background", "suspending",
    "suspended", "stopping", "stopped",    "failed",
};

const char *giii_app_state_name(giii_app_state_t s)
{
    return (unsigned)s < GIII_APP_STATE_COUNT ? STATE_NAMES[s] : "invalid";
}

#define B(x) (1u << (x))
static const uint16_t ALLOWED[GIII_APP_STATE_COUNT] = {
    [GIII_APP_INSTALLED] = B(GIII_APP_STARTING),
    [GIII_APP_STARTING] =
        B(GIII_APP_FOREGROUND) | B(GIII_APP_BACKGROUND) | B(GIII_APP_STOPPING) | B(GIII_APP_FAILED),
    [GIII_APP_FOREGROUND] =
        B(GIII_APP_BACKGROUND) | B(GIII_APP_SUSPENDING) | B(GIII_APP_STOPPING) | B(GIII_APP_FAILED),
    [GIII_APP_BACKGROUND] =
        B(GIII_APP_FOREGROUND) | B(GIII_APP_SUSPENDING) | B(GIII_APP_STOPPING) | B(GIII_APP_FAILED),
    [GIII_APP_SUSPENDING] = B(GIII_APP_SUSPENDED) | B(GIII_APP_STOPPING) | B(GIII_APP_FAILED),
    [GIII_APP_SUSPENDED] =
        B(GIII_APP_FOREGROUND) | B(GIII_APP_BACKGROUND) | B(GIII_APP_STOPPING) | B(GIII_APP_FAILED),
    [GIII_APP_STOPPING] = B(GIII_APP_STOPPED) | B(GIII_APP_FAILED),
    [GIII_APP_STOPPED] = B(GIII_APP_STARTING),
    [GIII_APP_FAILED] = B(GIII_APP_STARTING),
};
#undef B

bool giii_app_transition_allowed(giii_app_state_t from, giii_app_state_t to)
{
    if ((unsigned)from >= GIII_APP_STATE_COUNT || (unsigned)to >= GIII_APP_STATE_COUNT) {
        return false;
    }
    return (ALLOWED[from] & (1u << to)) != 0;
}

static int64_t now_us(const giii_supervisor_t *s)
{
    const giii_platform_t *p = s->cfg.platform;
    return p->monotonic_us(p->ctx);
}

static void logx(giii_supervisor_t *s, uint8_t lvl, giii_owner_t owner, uint16_t code, int32_t a,
                 int32_t b, const char *text)
{
    giii_log_add(&s->log, now_us(s), lvl, owner, code, a, b, text);
}

giii_app_instance_t *giii_sup_app(giii_supervisor_t *s, giii_owner_t id)
{
    if (id == GIII_OWNER_OS || id == GIII_OWNER_NONE || id > s->cfg.max_apps) {
        return NULL;
    }
    giii_app_instance_t *a = &s->apps[id - 1];
    return a->used ? a : NULL;
}

static const char *app_name(const giii_app_instance_t *a)
{
    return a->desc != NULL && a->desc->id != NULL ? a->desc->id : "?";
}

static giii_err_t set_state(giii_supervisor_t *s, giii_app_instance_t *a, giii_app_state_t to)
{
    giii_app_state_t from = (giii_app_state_t)a->state;
    if (from == to) {
        return GIII_OK;
    }
    if (!giii_app_transition_allowed(from, to)) {
        return GIII_ERR_STATE;
    }
    a->state = (uint8_t)to;
    a->state_since_us = now_us(s);
    logx(s, GIII_LOG_LVL_INFO, a->id, GIII_LC_APP_STATE, (int32_t)from, (int32_t)to, app_name(a));
    return GIII_OK;
}

static void post_sys(giii_supervisor_t *s, giii_app_instance_t *a, uint16_t type, giii_handle_t h,
                     int32_t x, int32_t y)
{
    giii_event_t ev = {.type = type, .handle = h, .a = x, .b = y, .t_us = now_us(s)};
    if (giii_equeue_push(&a->queue, &ev) != GIII_OK) {
        /* Reserved space exhausted: the app is not processing system events at all. */
        logx(s, GIII_LOG_LVL_WARN, a->id, GIII_LC_EVENTS_DROPPED, type, 0, app_name(a));
    }
}

static void on_lease(void *ctx, giii_owner_t owner, giii_handle_t lease, giii_resource_id_t res,
                     giii_lease_notify_t what)
{
    giii_supervisor_t *s = ctx;
    logx(s, GIII_LOG_LVL_INFO, owner, GIII_LC_LEASE, res, what, s->resources[res].desc.name);
    giii_app_instance_t *a = giii_sup_app(s, owner);
    if (a != NULL) {
        post_sys(s, a,
                 what == GIII_LEASE_NOTIFY_GRANTED ? GIII_EVT_LEASE_GRANTED
                                                   : GIII_EVT_LEASE_REVOKED,
                 lease, res, 0);
    }
}

static void on_request_done(void *ctx, giii_owner_t owner, giii_handle_t req, giii_err_t result,
                            int32_t value)
{
    giii_supervisor_t *s = ctx;
    giii_app_instance_t *a = giii_sup_app(s, owner);
    if (a != NULL) {
        post_sys(s, a, GIII_EVT_REQUEST_DONE, req, result, value);
    }
}

giii_err_t giii_sup_init(giii_supervisor_t *s, const giii_supervisor_config_t *cfg,
                         giii_app_instance_t *apps)
{
    if (s == NULL || cfg == NULL || cfg->platform == NULL || apps == NULL || cfg->max_apps == 0 ||
        cfg->max_apps >= GIII_OWNER_NONE) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(s, 0, sizeof(*s));
    s->cfg = *cfg;
    if (s->cfg.events_per_round == 0) {
        s->cfg.events_per_round = 8;
    }
    s->apps = apps;
    memset(apps, 0, sizeof(*apps) * cfg->max_apps);
    s->foreground = GIII_OWNER_NONE;
    s->shell = GIII_OWNER_NONE;
    giii_htable_init(&s->handles, s->handle_slots, GIII_SUP_HANDLES);
    giii_arbiter_init(&s->arbiter, &s->handles, s->resources, GIII_SUP_RESOURCES, s->leases,
                      GIII_SUP_LEASES, on_lease, s);
    giii_requests_init(&s->requests, &s->handles, s->request_recs, GIII_SUP_REQUESTS,
                       on_request_done, s);
    giii_registry_init(&s->services, s->service_items, GIII_SUP_SERVICES);
    giii_log_init(&s->log, s->log_recs, GIII_SUP_LOG);
    logx(s, GIII_LOG_LVL_INFO, GIII_OWNER_OS, GIII_LC_BOOT, cfg->max_apps,
         (int32_t)cfg->mem_pool_bytes, "supervisor");
    return GIII_OK;
}

giii_err_t giii_sup_add_runtime(giii_supervisor_t *s, const giii_runtime_t *rt)
{
    if (rt == NULL || rt->name == NULL || rt->create == NULL || rt->deliver == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    if (s->runtime_count >= GIII_SUP_MAX_RUNTIMES) {
        return GIII_ERR_NO_MEM;
    }
    s->runtimes[s->runtime_count++] = rt;
    return GIII_OK;
}

static const giii_runtime_t *find_runtime(const giii_supervisor_t *s, const char *name)
{
    for (uint8_t i = 0; i < s->runtime_count; i++) {
        if (name != NULL && strcmp(s->runtimes[i]->name, name) == 0) {
            return s->runtimes[i];
        }
    }
    return NULL;
}

static void why_set(char *why, size_t len, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static void why_set(char *why, size_t len, const char *fmt, ...)
{
    if (why == NULL || len == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(why, len, fmt, ap);
    va_end(ap);
}

static void free_intents_of(giii_supervisor_t *s, giii_owner_t owner)
{
    for (int i = 0; i < GIII_SUP_MAX_INTENTS; i++) {
        giii_intent_rec_t *r = &s->intents[i];
        if (r->used && r->receiver == owner) {
            giii_htable_free(&s->handles, r->handle, GIII_OWNER_OS);
            memset(r, 0, sizeof(*r));
        }
    }
}

typedef struct {
    giii_supervisor_t *s;
    giii_owner_t owner;
    uint16_t per_type[GIII_HTYPE_MAX + 1];
} leak_ctx_t;

static void on_leak(void *ctx, giii_handle_t h, uint8_t type, void *object)
{
    (void)h;
    (void)object;
    leak_ctx_t *l = ctx;
    l->per_type[type]++;
}

/* Releases everything the app owns; services first so they can stop hardware. */
static void reclaim(giii_supervisor_t *s, giii_app_instance_t *a)
{
    giii_registry_owner_exit(&s->services, a->id);
    giii_requests_cancel_owner(&s->requests, a->id);
    giii_arbiter_release_owner(&s->arbiter, a->id);
    free_intents_of(s, a->id);
    leak_ctx_t leaks = {.s = s, .owner = a->id};
    size_t n = giii_htable_revoke_owner(&s->handles, a->id, on_leak, &leaks);
    if (n > 0) {
        for (int t = 0; t <= GIII_HTYPE_MAX; t++) {
            if (leaks.per_type[t] > 0) {
                logx(s, GIII_LOG_LVL_WARN, a->id, GIII_LC_LEAK_RECLAIMED, t, leaks.per_type[t],
                     app_name(a));
            }
        }
    }
    if (a->runtime != NULL && a->runtime->destroy != NULL && a->rt_state != NULL) {
        a->runtime->destroy(a->runtime->ctx, a, a->rt_state);
    }
    a->rt_state = NULL;
    s->mem_committed -= a->mem_granted;
    a->mem_granted = 0;
    a->mem_used = 0;
    giii_equeue_clear(&a->queue);
    if (s->foreground == a->id) {
        s->foreground = GIII_OWNER_NONE;
    }
}

/* Moves the current foreground app out of the way for `next`. */
static void demote_foreground(giii_supervisor_t *s, giii_owner_t next)
{
    giii_app_instance_t *cur = giii_sup_app(s, s->foreground);
    if (cur == NULL || cur->id == next) {
        return;
    }
    if (cur->state == GIII_APP_FOREGROUND) {
        bool keep_running =
            cur->desc->background && (cur->perms_granted & GIII_PERM_BACKGROUND) != 0;
        if (keep_running) {
            set_state(s, cur, GIII_APP_BACKGROUND);
            post_sys(s, cur, GIII_EVT_BACKGROUND, 0, 0, 0);
        } else {
            set_state(s, cur, GIII_APP_SUSPENDING);
            post_sys(s, cur, GIII_EVT_SUSPEND, 0, 0, 0);
        }
    }
    s->foreground = GIII_OWNER_NONE;
}

static void make_foreground(giii_supervisor_t *s, giii_app_instance_t *a)
{
    demote_foreground(s, a->id);
    if (a->state == GIII_APP_SUSPENDED) {
        post_sys(s, a, GIII_EVT_RESUME, 0, 0, 0);
    }
    set_state(s, a, GIII_APP_FOREGROUND);
    post_sys(s, a, GIII_EVT_FOREGROUND, 0, 0, 0);
    s->foreground = a->id;
}

static giii_err_t check_features(giii_supervisor_t *s, const giii_app_desc_t *d, char *why,
                                 size_t len)
{
    if (d->required_features == NULL) {
        return GIII_OK;
    }
    for (const char *const *f = d->required_features; *f != NULL; f++) {
        giii_feature_status_t st = s->cfg.feature_query != NULL
                                       ? s->cfg.feature_query(s->cfg.feature_ctx, *f)
                                       : GIII_FEATURE_UNSUPPORTED;
        if (st == GIII_FEATURE_UNSUPPORTED) {
            why_set(why, len, "required feature %s is not available on this device", *f);
            return GIII_ERR_UNSUPPORTED;
        }
        if (st == GIII_FEATURE_UNAVAILABLE) {
            why_set(why, len, "required feature %s is currently unavailable", *f);
            return GIII_ERR_UNAVAILABLE;
        }
    }
    return GIII_OK;
}

static giii_app_instance_t *find_by_package(giii_supervisor_t *s, const char *id)
{
    for (uint16_t i = 0; i < s->cfg.max_apps; i++) {
        giii_app_instance_t *a = &s->apps[i];
        if (a->used && a->desc != NULL && strcmp(a->desc->id, id) == 0) {
            return a;
        }
    }
    return NULL;
}

giii_err_t giii_sup_launch(giii_supervisor_t *s, const giii_app_desc_t *d, bool foreground,
                           giii_owner_t *out, char *why, size_t why_len)
{
    if (d == NULL || d->id == NULL || out == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    why_set(why, why_len, "%s", "");
    giii_err_t err = GIII_OK;
    const giii_runtime_t *rt = find_runtime(s, d->runtime);
    if (rt == NULL) {
        why_set(why, why_len, "runtime %s is not installed", d->runtime ? d->runtime : "(none)");
        err = GIII_ERR_UNSUPPORTED;
    } else if ((d->sdk_min >> 16) != (GIII_SDK_VERSION >> 16) || d->sdk_min > GIII_SDK_VERSION) {
        why_set(why, why_len, "app needs SDK %u.%u.%u, OS provides %u.%u.%u",
                (unsigned)(d->sdk_min >> 16), (unsigned)((d->sdk_min >> 8) & 0xff),
                (unsigned)(d->sdk_min & 0xff), GIII_SDK_VERSION_MAJOR, GIII_SDK_VERSION_MINOR,
                GIII_SDK_VERSION_PATCH);
        err = GIII_ERR_INCOMPATIBLE;
    } else if (d->permissions & GIII_PERM_SYSTEM) {
        why_set(why, why_len, "%s", "system permission cannot be requested by a package");
        err = GIII_ERR_DENIED;
    } else {
        err = check_features(s, d, why, why_len);
    }
    if (err == GIII_OK && rt->validate != NULL) {
        err = rt->validate(rt->ctx, d, why, why_len);
    }
    if (err != GIII_OK) {
        logx(s, GIII_LOG_LVL_WARN, GIII_OWNER_OS, GIII_LC_LAUNCH_REFUSED, err, 0, d->id);
        return err;
    }

    giii_app_instance_t *a = find_by_package(s, d->id);
    if (a != NULL && a->state != GIII_APP_STOPPED && a->state != GIII_APP_FAILED) {
        *out = a->id;
        if (foreground) {
            make_foreground(s, a);
        }
        return GIII_ERR_EXISTS;
    }

    uint32_t reserve = d->is_shell ? 0 : s->cfg.mem_reserve_bytes;
    uint32_t used = s->mem_committed + reserve;
    uint32_t available = s->cfg.mem_pool_bytes > used ? s->cfg.mem_pool_bytes - used : 0;
    uint32_t want = d->mem_request > d->mem_min ? d->mem_request : d->mem_min;
    uint32_t grant = want < available ? want : available;
    if (grant < d->mem_min) {
        why_set(why, why_len, "needs %u bytes of memory, %u available (requested %u)",
                (unsigned)d->mem_min, (unsigned)available, (unsigned)want);
        logx(s, GIII_LOG_LVL_WARN, GIII_OWNER_OS, GIII_LC_LAUNCH_REFUSED, GIII_ERR_QUOTA,
             (int32_t)available, d->id);
        return GIII_ERR_QUOTA;
    }

    /* Same package relaunching keeps its slot; else a free slot; else a finished one. */
    uint32_t launches = a != NULL ? a->launches : 0;
    for (uint16_t i = 0; a == NULL && i < s->cfg.max_apps; i++) {
        if (!s->apps[i].used) {
            a = &s->apps[i];
        }
    }
    for (uint16_t i = 0; a == NULL && i < s->cfg.max_apps; i++) {
        uint8_t st = s->apps[i].state;
        if (st == GIII_APP_STOPPED || st == GIII_APP_FAILED) {
            a = &s->apps[i];
        }
    }
    if (a == NULL) {
        why_set(why, why_len, "too many apps running (%u)", (unsigned)s->cfg.max_apps);
        return GIII_ERR_QUOTA;
    }
    giii_owner_t id = (giii_owner_t)(a - s->apps + 1);
    memset(a, 0, sizeof(*a));
    a->used = true;
    a->id = id;
    a->state = GIII_APP_INSTALLED;
    a->desc = d;
    a->runtime = rt;
    a->launches = launches + 1;
    giii_equeue_init(&a->queue, a->queue_buf, GIII_SUP_QUEUE_LEN, GIII_SUP_QUEUE_RESERVED);
    a->mem_granted = grant;
    s->mem_committed += grant;
    uint32_t perms =
        s->cfg.permissions_for != NULL ? s->cfg.permissions_for(s->cfg.perm_ctx, d) : 0;
    a->perms_granted = perms & d->permissions & ~(uint32_t)GIII_PERM_SYSTEM;
    if (d->is_shell) {
        a->perms_granted |= GIII_PERM_SYSTEM | GIII_PERM_BACKGROUND;
        s->shell = id;
    }
    set_state(s, a, GIII_APP_STARTING);
    err = rt->create(rt->ctx, a, &a->rt_state);
    if (err != GIII_OK) {
        why_set(why, why_len, "runtime %s failed to create the app (%s)", rt->name,
                giii_err_name(err));
        giii_sup_fault(s, id, err);
        return err;
    }
    post_sys(s, a, GIII_EVT_START, 0, (int32_t)grant, 0);
    if (foreground) {
        make_foreground(s, a);
    } else {
        set_state(s, a, GIII_APP_BACKGROUND);
    }
    *out = id;
    return GIII_OK;
}

giii_err_t giii_sup_stop(giii_supervisor_t *s, giii_owner_t id, giii_err_t reason)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (a->state == GIII_APP_STOPPING) {
        return GIII_OK;
    }
    giii_err_t err = set_state(s, a, GIII_APP_STOPPING);
    if (err != GIII_OK) {
        return err;
    }
    a->exit_reason = reason;
    a->stop_deadline_us = now_us(s) + s->cfg.stop_deadline_us;
    post_sys(s, a, GIII_EVT_STOP, 0, reason, 0);
    return GIII_OK;
}

static void after_exit(giii_supervisor_t *s, giii_owner_t id)
{
    if (id == s->shell) {
        s->shell = GIII_OWNER_NONE;
    } else if (s->foreground == GIII_OWNER_NONE) {
        giii_app_instance_t *shell = giii_sup_app(s, s->shell);
        if (shell != NULL && shell->state != GIII_APP_STOPPING) {
            make_foreground(s, shell);
        }
    }
}

giii_err_t giii_sup_stopped(giii_supervisor_t *s, giii_owner_t id)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (a->state != GIII_APP_STOPPING) {
        return GIII_ERR_STATE;
    }
    reclaim(s, a);
    set_state(s, a, GIII_APP_STOPPED);
    after_exit(s, id);
    return GIII_OK;
}

giii_err_t giii_sup_fault(giii_supervisor_t *s, giii_owner_t id, giii_err_t reason)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (a->state == GIII_APP_FAILED || a->state == GIII_APP_STOPPED) {
        return GIII_OK;
    }
    logx(s, GIII_LOG_LVL_ERROR, id, GIII_LC_APP_FAULT, reason, 0, app_name(a));
    a->exit_reason = reason;
    reclaim(s, a);
    if (set_state(s, a, GIII_APP_FAILED) != GIII_OK) {
        a->state = GIII_APP_FAILED; /* every live state may fail */
    }
    after_exit(s, id);
    return GIII_OK;
}

giii_err_t giii_sup_bring_to_front(giii_supervisor_t *s, giii_owner_t id)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (a->state != GIII_APP_BACKGROUND && a->state != GIII_APP_SUSPENDED &&
        a->state != GIII_APP_FOREGROUND) {
        return GIII_ERR_STATE;
    }
    make_foreground(s, a);
    return GIII_OK;
}

giii_err_t giii_sup_home(giii_supervisor_t *s)
{
    giii_app_instance_t *shell = giii_sup_app(s, s->shell);
    logx(s, GIII_LOG_LVL_INFO, s->foreground, GIII_LC_HOME, 0, 0, "home");
    if (shell == NULL) {
        demote_foreground(s, GIII_OWNER_NONE);
        return GIII_ERR_UNAVAILABLE; /* caller starts the builtin recovery shell */
    }
    if (s->foreground == shell->id) {
        return GIII_OK;
    }
    make_foreground(s, shell);
    return GIII_OK;
}

giii_err_t giii_sup_suspend(giii_supervisor_t *s, giii_owner_t id)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_err_t err = set_state(s, a, GIII_APP_SUSPENDING);
    if (err == GIII_OK) {
        post_sys(s, a, GIII_EVT_SUSPEND, 0, 0, 0);
        if (s->foreground == id) {
            s->foreground = GIII_OWNER_NONE;
        }
    }
    return err;
}

giii_err_t giii_sup_resume(giii_supervisor_t *s, giii_owner_t id, bool foreground)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (a->state != GIII_APP_SUSPENDED) {
        return GIII_ERR_STATE;
    }
    if (foreground) {
        make_foreground(s, a);
        return GIII_OK;
    }
    post_sys(s, a, GIII_EVT_RESUME, 0, 0, 0);
    return set_state(s, a, GIII_APP_BACKGROUND);
}

giii_err_t giii_sup_post(giii_supervisor_t *s, giii_owner_t id, const giii_event_t *ev)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a == NULL || ev == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (a->state == GIII_APP_STOPPED || a->state == GIII_APP_FAILED) {
        return GIII_ERR_STATE;
    }
    return giii_equeue_push(&a->queue, ev);
}

static void deliver_one(giii_supervisor_t *s, giii_app_instance_t *a, const giii_event_t *ev)
{
    int64_t t0 = now_us(s);
    giii_err_t err = a->runtime->deliver(a->runtime->ctx, a, a->rt_state, ev);
    int64_t dt = now_us(s) - t0;
    a->events_delivered++;
    a->handler_us_total += dt;
    if (dt > a->handler_us_max) {
        a->handler_us_max = dt;
    }
    if (s->cfg.slow_handler_us > 0 && dt > s->cfg.slow_handler_us) {
        logx(s, GIII_LOG_LVL_WARN, a->id, GIII_LC_SLOW_HANDLER, (int32_t)dt, ev->type, app_name(a));
    }
    if (err == GIII_ERR_AGAIN) {
        return; /* handed to the app's own task; it acknowledges later */
    }
    if (err != GIII_OK) {
        giii_sup_fault(s, a->id, err);
        return;
    }
    if (ev->type == GIII_EVT_SUSPEND && a->state == GIII_APP_SUSPENDING) {
        set_state(s, a, GIII_APP_SUSPENDED);
    } else if (ev->type == GIII_EVT_STOP && a->state == GIII_APP_STOPPING) {
        giii_sup_stopped(s, a->id); /* returning from the STOP handler acknowledges it */
    }
}

static bool has_system_event(const giii_equeue_t *q, uint16_t type)
{
    for (uint16_t i = 0; i < q->count; i++) {
        uint16_t t = q->buf[(q->head + i) % q->capacity].type;
        if (giii_event_is_system(t) && (type == 0 || t == type)) {
            return true;
        }
    }
    return false;
}

static bool receives_events(const giii_app_instance_t *a)
{
    switch (a->state) {
    case GIII_APP_STARTING:
    case GIII_APP_FOREGROUND:
    case GIII_APP_BACKGROUND:
    case GIII_APP_SUSPENDING:
    case GIII_APP_STOPPING:
        return true;
    default:
        return false;
    }
}

static void dispatch(giii_supervisor_t *s, giii_app_instance_t *a)
{
    giii_event_t ev;
    /* System events first, ahead of any backlog: lifecycle never waits on a flood. */
    while (a->used && a->queue.count > 0) {
        bool suspended = a->state == GIII_APP_SUSPENDED;
        if (suspended && !has_system_event(&a->queue, GIII_EVT_RESUME) &&
            !has_system_event(&a->queue, GIII_EVT_STOP)) {
            break; /* a suspended app only wakes for RESUME (or STOP) */
        }
        if (!suspended && !receives_events(a)) {
            break;
        }
        if (!giii_equeue_pop_system(&a->queue, &ev)) {
            break;
        }
        deliver_one(s, a, &ev);
    }
    uint16_t ordinary = 0;
    while (a->used && receives_events(a) && ordinary < s->cfg.events_per_round &&
           giii_equeue_pop(&a->queue, &ev)) {
        ordinary++; /* fairness: the rest waits for the next tick */
        deliver_one(s, a, &ev);
    }
}

static void expire_intents(giii_supervisor_t *s, int64_t now)
{
    for (int i = 0; i < GIII_SUP_MAX_INTENTS; i++) {
        giii_intent_rec_t *r = &s->intents[i];
        if (r->used && r->expires_us > 0 && now >= r->expires_us) {
            giii_htable_free(&s->handles, r->handle, GIII_OWNER_OS);
            memset(r, 0, sizeof(*r));
        }
    }
}

static void enforce_stop_deadlines(giii_supervisor_t *s, int64_t now)
{
    for (uint16_t i = 0; i < s->cfg.max_apps; i++) {
        giii_app_instance_t *a = &s->apps[i];
        if (!a->used || a->state != GIII_APP_STOPPING || now < a->stop_deadline_us) {
            continue;
        }
        logx(s, GIII_LOG_LVL_WARN, a->id, GIII_LC_STOP_TIMEOUT, 0, 0, app_name(a));
        if (a->runtime->interruptible && a->runtime->interrupt != NULL &&
            a->runtime->interrupt(a->runtime->ctx, a, a->rt_state) == GIII_OK) {
            a->exit_reason = GIII_ERR_TIMEOUT;
            giii_sup_stopped(s, a->id);
            continue;
        }
        /* Not safely interruptible (native code): do not pretend it stopped. */
        logx(s, GIII_LOG_LVL_ERROR, a->id, GIII_LC_SAFE_REBOOT, GIII_ERR_TIMEOUT, 0, app_name(a));
        a->state = GIII_APP_FAILED;
        a->exit_reason = GIII_ERR_TIMEOUT;
        if (s->foreground == a->id) {
            s->foreground = GIII_OWNER_NONE;
        }
        if (s->cfg.request_safe_reboot != NULL) {
            s->cfg.request_safe_reboot(s->cfg.reboot_ctx, a->id, GIII_ERR_TIMEOUT);
        }
    }
}

void giii_sup_tick(giii_supervisor_t *s)
{
    int64_t now = now_us(s);
    giii_requests_expire(&s->requests, now);
    expire_intents(s, now);
    enforce_stop_deadlines(s, now);
    uint16_t n = s->cfg.max_apps;
    if (n == 0) {
        return; /* not initialised */
    }
    for (uint16_t k = 0; k < n; k++) {
        giii_app_instance_t *a = &s->apps[(s->rr_next + k) % n];
        if (a->used) {
            dispatch(s, a);
        }
    }
    s->rr_next = (uint16_t)((s->rr_next + 1) % n);
}

giii_err_t giii_sup_mem_charge(giii_supervisor_t *s, giii_owner_t id, uint32_t bytes)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (bytes > a->mem_granted - a->mem_used) {
        return GIII_ERR_QUOTA;
    }
    a->mem_used += bytes;
    if (a->mem_used > a->mem_peak) {
        a->mem_peak = a->mem_used;
    }
    return GIII_OK;
}

void giii_sup_mem_uncharge(giii_supervisor_t *s, giii_owner_t id, uint32_t bytes)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a != NULL) {
        a->mem_used = bytes > a->mem_used ? 0 : a->mem_used - bytes;
    }
}

bool giii_sup_has_perm(const giii_supervisor_t *s, giii_owner_t id, uint32_t perm)
{
    if (id == GIII_OWNER_OS) {
        return true;
    }
    if (id == GIII_OWNER_NONE || id > s->cfg.max_apps || !s->apps[id - 1].used) {
        return false;
    }
    return (s->apps[id - 1].perms_granted & perm) == perm;
}

giii_err_t giii_sup_grant(giii_supervisor_t *s, giii_owner_t id, uint32_t perms)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    if (perms & GIII_PERM_SYSTEM) {
        return GIII_ERR_DENIED;
    }
    a->perms_granted |= perms;
    logx(s, GIII_LOG_LVL_INFO, id, GIII_LC_PERMISSION, (int32_t)perms, 1, app_name(a));
    post_sys(s, a, GIII_EVT_PERMISSION_CHANGED, 0, (int32_t)perms, 1);
    return GIII_OK;
}

giii_err_t giii_sup_revoke(giii_supervisor_t *s, giii_owner_t id, uint32_t perms)
{
    giii_app_instance_t *a = giii_sup_app(s, id);
    if (a == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    a->perms_granted &= ~perms;
    logx(s, GIII_LOG_LVL_INFO, id, GIII_LC_PERMISSION, (int32_t)perms, 0, app_name(a));
    giii_registry_permission_revoked(&s->services, id, perms);
    post_sys(s, a, GIII_EVT_PERMISSION_CHANGED, 0, (int32_t)perms, 0);
    return GIII_OK;
}

giii_err_t giii_sup_acquire(giii_supervisor_t *s, giii_owner_t id, const char *resource,
                            uint8_t flags, giii_handle_t *lease, giii_lease_result_t *result)
{
    giii_resource_id_t res;
    giii_err_t err = giii_arbiter_find(&s->arbiter, resource, &res);
    if (err != GIII_OK) {
        return GIII_ERR_UNSUPPORTED;
    }
    uint8_t prio;
    if (id == GIII_OWNER_OS || id == s->shell) {
        prio = GIII_PRIO_SYSTEM;
    } else {
        giii_app_instance_t *a = giii_sup_app(s, id);
        if (a == NULL) {
            return GIII_ERR_NOT_FOUND;
        }
        prio = a->state == GIII_APP_FOREGROUND ? GIII_PRIO_FOREGROUND : GIII_PRIO_BACKGROUND;
        flags |= GIII_LEASE_PREEMPTIBLE; /* the OS can always take resources back */
    }
    return giii_arbiter_acquire(&s->arbiter, res, id, prio, flags, lease, result);
}

static bool accepts(const giii_app_desc_t *d, const char *action)
{
    if (d->intent_actions == NULL) {
        return false;
    }
    for (const char *const *a = d->intent_actions; *a != NULL; a++) {
        if (strcmp(*a, action) == 0) {
            return true;
        }
    }
    return false;
}

giii_err_t giii_sup_send_intent(giii_supervisor_t *s, giii_owner_t sender, giii_owner_t target,
                                const char *action, const char *type, const void *data,
                                uint16_t len, int64_t ttl_us)
{
    if (action == NULL || type == NULL || (len > 0 && data == NULL)) {
        return GIII_ERR_INVALID_ARG;
    }
    if (len > sizeof(((giii_intent_rec_t *)0)->data) || strlen(action) >= 32 ||
        strlen(type) >= 32) {
        return GIII_ERR_OVERFLOW;
    }
    giii_app_instance_t *dst = giii_sup_app(s, target);
    if (dst == NULL || dst->state == GIII_APP_STOPPED || dst->state == GIII_APP_FAILED) {
        return GIII_ERR_NOT_FOUND;
    }
    if (!accepts(dst->desc, action)) {
        return GIII_ERR_DENIED;
    }
    giii_intent_rec_t *r = NULL;
    for (int i = 0; i < GIII_SUP_MAX_INTENTS; i++) {
        if (!s->intents[i].used) {
            r = &s->intents[i];
            break;
        }
    }
    if (r == NULL) {
        return GIII_ERR_AGAIN;
    }
    giii_handle_t h;
    giii_err_t err = giii_htable_alloc(&s->handles, GIII_HTYPE_INTENT, target, r, &h);
    if (err != GIII_OK) {
        return err;
    }
    memset(r, 0, sizeof(*r));
    r->used = true;
    r->sender = sender;
    giii_app_instance_t *src = giii_sup_app(s, sender);
    r->sender_perms = sender == GIII_OWNER_OS ? GIII_PERM_SYSTEM
                      : src != NULL           ? src->perms_granted
                                              : 0;
    r->receiver = target;
    (void)snprintf(r->action, sizeof(r->action), "%s", action);
    (void)snprintf(r->type, sizeof(r->type), "%s", type);
    r->len = len;
    if (len > 0) {
        memcpy(r->data, data, len);
    }
    r->expires_us = ttl_us > 0 ? now_us(s) + ttl_us : 0;
    r->handle = h;
    logx(s, GIII_LOG_LVL_INFO, sender, GIII_LC_INTENT, target, len, action);
    post_sys(s, dst, GIII_EVT_INTENT, h, sender, len);
    return GIII_OK;
}

giii_err_t giii_sup_read_intent(giii_supervisor_t *s, giii_owner_t receiver, giii_handle_t h,
                                const giii_intent_rec_t **out)
{
    void *obj = NULL;
    giii_err_t err = giii_htable_get(&s->handles, h, GIII_HTYPE_INTENT, receiver, &obj);
    if (err == GIII_OK) {
        *out = obj;
    }
    return err;
}

giii_err_t giii_sup_done_intent(giii_supervisor_t *s, giii_owner_t receiver, giii_handle_t h)
{
    const giii_intent_rec_t *r = NULL;
    giii_err_t err = giii_sup_read_intent(s, receiver, h, &r);
    if (err != GIII_OK) {
        return err;
    }
    giii_htable_free(&s->handles, h, GIII_OWNER_OS);
    memset((giii_intent_rec_t *)r, 0, sizeof(*r));
    return GIII_OK;
}

void giii_sup_diag(const giii_supervisor_t *s, giii_sup_diag_t *out)
{
    memset(out, 0, sizeof(*out));
    for (uint16_t i = 0; i < s->cfg.max_apps; i++) {
        const giii_app_instance_t *a = &s->apps[i];
        if (!a->used) {
            continue;
        }
        if (a->state != GIII_APP_STOPPED && a->state != GIII_APP_FAILED) {
            out->apps_running++;
        }
        out->events_dropped_total += a->queue.dropped;
    }
    out->handles_used = s->handles.used;
    out->handles_high_water = s->handles.high_water;
    out->mem_committed = s->mem_committed;
    out->mem_pool = s->cfg.mem_pool_bytes;
    out->foreground = s->foreground;
}
