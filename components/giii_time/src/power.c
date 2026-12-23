#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "giii/time/power.h"

static giii_err_t say(char *why, size_t len, const char *fmt, ...)
{
    if (why != NULL && len > 0) {
        va_list ap;
        va_start(ap, fmt);
        (void)vsnprintf(why, len, fmt, ap);
        va_end(ap);
    }
    return GIII_ERR_INVALID_ARG;
}

void giii_power_policy_default(giii_power_policy_t *p)
{
    memset(p, 0, sizeof(*p));
    p->dim_after_s = 30;
    p->off_after_s = 60;
    p->light_after_s = 5;
    p->deep_after_s = 0; /* off until wake sources are verified on hardware */
    p->dim_level = 40;
    p->low_percent = 15;
    p->critical_percent = 5;
    p->critical_mv = 3350;
    p->shutdown_grace_s = 20;
}

giii_err_t giii_power_policy_check(const giii_power_policy_t *p, char *why, size_t why_len)
{
    if (p->dim_after_s != 0 && (p->dim_after_s < 5 || p->dim_after_s > 3600)) {
        return say(why, why_len, "dim_after_s must be 0 or 5..3600");
    }
    if (p->off_after_s != 0 &&
        (p->off_after_s < 10 || p->off_after_s > 7200 || p->off_after_s < p->dim_after_s)) {
        return say(why, why_len, "off_after_s must be 0 or 10..7200 and not before dimming");
    }
    if (p->light_after_s > 3600 || p->deep_after_s > 86400) {
        return say(why, why_len, "sleep delays out of range");
    }
    if (p->deep_after_s != 0 && p->light_after_s != 0 && p->deep_after_s < p->light_after_s) {
        return say(why, why_len, "deep sleep cannot come before light sleep");
    }
    if (p->dim_level < 1) {
        return say(why, why_len, "dim_level must be 1..255 (0 is screen off)");
    }
    if (p->critical_percent < 3 || p->critical_percent > 15) {
        return say(why, why_len, "critical_percent must be 3..15");
    }
    if (p->low_percent <= p->critical_percent || p->low_percent > 40) {
        return say(why, why_len, "low_percent must be above critical and at most 40");
    }
    if (p->critical_mv < 3200 || p->critical_mv > 3600) {
        return say(why, why_len, "critical_mv must be 3200..3600");
    }
    if (p->shutdown_grace_s < 5 || p->shutdown_grace_s > 120) {
        return say(why, why_len, "shutdown_grace_s must be 5..120");
    }
    return GIII_OK;
}

void giii_power_init(giii_power_t *pm, int64_t now_us)
{
    memset(pm, 0, sizeof(*pm));
    giii_power_policy_default(&pm->policy);
    pm->state = GIII_PWR_ACTIVE;
    pm->last_activity_us = now_us;
    for (int i = 0; i < GIII_POWER_LOCKS; i++) {
        pm->usage[i].owner = GIII_OWNER_NONE;
    }
}

giii_err_t giii_power_set_policy(giii_power_t *pm, const giii_power_policy_t *p, char *why,
                                 size_t why_len)
{
    giii_err_t err = giii_power_policy_check(p, why, why_len);
    if (err == GIII_OK) {
        pm->policy = *p;
    }
    return err;
}

uint32_t giii_power_activity(giii_power_t *pm, int64_t now_us)
{
    pm->last_activity_us = now_us;
    if (pm->state == GIII_PWR_ACTIVE || pm->state == GIII_PWR_SHUTDOWN) {
        return 0;
    }
    pm->state = GIII_PWR_ACTIVE;
    return GIII_PWR_ACT_SCREEN_ON;
}

static giii_power_usage_t *usage_slot(giii_power_t *pm, giii_owner_t owner)
{
    for (int i = 0; i < GIII_POWER_LOCKS; i++) {
        if (pm->usage[i].owner == owner) {
            return &pm->usage[i];
        }
    }
    for (int i = 0; i < GIII_POWER_LOCKS; i++) {
        if (pm->usage[i].owner == GIII_OWNER_NONE) {
            pm->usage[i].owner = owner;
            return &pm->usage[i];
        }
    }
    return NULL;
}

const giii_power_usage_t *giii_power_usage_of(const giii_power_t *pm, giii_owner_t owner)
{
    for (int i = 0; i < GIII_POWER_LOCKS; i++) {
        if (pm->usage[i].owner == owner) {
            return &pm->usage[i];
        }
    }
    return NULL;
}

giii_err_t giii_power_lock(giii_power_t *pm, giii_owner_t owner, uint8_t kind, const char *reason,
                           int64_t now_us, uint16_t *out)
{
    if (kind < GIII_LOCK_SCREEN || kind >= GIII_LOCK_KIND_COUNT) {
        return GIII_ERR_INVALID_ARG;
    }
    for (int i = 0; i < GIII_POWER_LOCKS; i++) {
        giii_power_lock_t *l = &pm->locks[i];
        if (!l->used) {
            uint8_t gen = (uint8_t)(l->gen == 255 ? 1 : l->gen + 1);
            memset(l, 0, sizeof(*l));
            l->used = true;
            l->gen = gen;
            l->kind = kind;
            l->owner = owner;
            l->since_us = now_us;
            (void)snprintf(l->reason, sizeof(l->reason), "%s", reason != NULL ? reason : "");
            *out = (uint16_t)((gen << 8) | (unsigned)(i + 1));
            return GIII_OK;
        }
    }
    return GIII_ERR_NO_SPACE;
}

static void drop(giii_power_t *pm, giii_power_lock_t *l, int64_t now_us)
{
    giii_power_usage_t *u = usage_slot(pm, l->owner);
    if (u != NULL) {
        u->held_us[l->kind] += now_us - l->since_us;
    }
    uint8_t gen = l->gen;
    memset(l, 0, sizeof(*l));
    l->gen = gen;
}

giii_err_t giii_power_unlock(giii_power_t *pm, giii_owner_t owner, uint16_t lock, int64_t now_us)
{
    unsigned idx = lock & 0xFFu;
    if (idx == 0 || idx > GIII_POWER_LOCKS) {
        return GIII_ERR_STALE_HANDLE;
    }
    giii_power_lock_t *l = &pm->locks[idx - 1];
    if (!l->used || l->gen != (lock >> 8)) {
        return GIII_ERR_STALE_HANDLE;
    }
    if (l->owner != owner) {
        return GIII_ERR_DENIED;
    }
    drop(pm, l, now_us);
    return GIII_OK;
}

uint16_t giii_power_release_owner(giii_power_t *pm, giii_owner_t owner, int64_t now_us)
{
    uint16_t n = 0;
    for (int i = 0; i < GIII_POWER_LOCKS; i++) {
        if (pm->locks[i].used && pm->locks[i].owner == owner) {
            drop(pm, &pm->locks[i], now_us);
            n++;
        }
    }
    return n;
}

bool giii_power_locked(const giii_power_t *pm, uint8_t kind)
{
    for (int i = 0; i < GIII_POWER_LOCKS; i++) {
        if (pm->locks[i].used && pm->locks[i].kind == kind) {
            return true;
        }
    }
    return false;
}

static uint32_t battery(giii_power_t *pm, int64_t now, const giii_battery_t *b)
{
    uint32_t act = 0;
    pm->battery = *b;
    if (pm->vbus_known && b->vbus != pm->vbus) {
        act |= b->vbus ? GIII_PWR_ACT_VBUS_ON : GIII_PWR_ACT_VBUS_LOST;
    }
    pm->vbus = b->vbus;
    pm->vbus_known = true;
    if (!b->present) {
        return act; /* USB-powered without a battery: nothing to protect */
    }
    const giii_power_policy_t *p = &pm->policy;
    bool low_gauge = b->percent >= 0 && b->percent <= p->critical_percent;
    bool low_volt = b->mv > 0 && b->mv < p->critical_mv;
    bool critical_now = !b->vbus && (low_gauge || low_volt);
    if (critical_now && !pm->critical) {
        pm->critical = true;
        pm->critical_since_us = now;
        act |= GIII_PWR_ACT_SAVE_NOW | GIII_PWR_ACT_BLOCK_UPDATES;
    } else if (pm->critical) {
        /* hysteresis: leave critical only with external power or a clear margin */
        bool recovered = b->vbus || (b->percent >= 0 && b->percent >= p->critical_percent + 3 &&
                                     b->mv >= p->critical_mv + 100);
        if (recovered) {
            pm->critical = false;
            act |= GIII_PWR_ACT_ALLOW_UPDATES;
        } else {
            int64_t grace = (int64_t)p->shutdown_grace_s * 1000000;
            bool io = giii_power_locked(pm, GIII_LOCK_CRITICAL_IO);
            /* a running save gets one more grace period, never an unlimited one */
            if (now - pm->critical_since_us >= (io ? 2 * grace : grace)) {
                pm->state = GIII_PWR_SHUTDOWN;
                act |= GIII_PWR_ACT_SHUTDOWN;
            }
        }
    }
    if (!b->vbus && b->percent >= 0 && b->percent <= p->low_percent && !pm->low_warned) {
        pm->low_warned = true;
        act |= GIII_PWR_ACT_WARN_LOW;
    } else if (b->vbus || (b->percent >= 0 && b->percent > p->low_percent + 3)) {
        pm->low_warned = false;
    }
    return act;
}

uint32_t giii_power_tick(giii_power_t *pm, int64_t now, const giii_battery_t *bat)
{
    if (pm->state == GIII_PWR_SHUTDOWN) {
        return 0;
    }
    uint32_t act = bat != NULL ? battery(pm, now, bat) : 0;
    if (pm->state == GIII_PWR_SHUTDOWN) {
        return act;
    }
    const giii_power_policy_t *p = &pm->policy;
    int64_t idle = now - pm->last_activity_us;
    bool keep_screen = giii_power_locked(pm, GIII_LOCK_SCREEN);
    if (keep_screen) {
        if (pm->state != GIII_PWR_ACTIVE) {
            pm->state = GIII_PWR_ACTIVE;
            act |= GIII_PWR_ACT_SCREEN_ON;
        }
        return act;
    }
    if (pm->state == GIII_PWR_ACTIVE && p->dim_after_s != 0 &&
        idle >= (int64_t)p->dim_after_s * 1000000) {
        pm->state = GIII_PWR_DIM;
        act |= GIII_PWR_ACT_DIM;
    }
    if (pm->state <= GIII_PWR_DIM && p->off_after_s != 0 &&
        idle >= (int64_t)p->off_after_s * 1000000) {
        pm->state = GIII_PWR_SCREEN_OFF;
        pm->screen_off_us = now;
        act |= GIII_PWR_ACT_SCREEN_OFF;
    }
    if (pm->state == GIII_PWR_SCREEN_OFF) {
        int64_t off = now - pm->screen_off_us;
        bool awake =
            giii_power_locked(pm, GIII_LOCK_AWAKE) || giii_power_locked(pm, GIII_LOCK_CRITICAL_IO);
        bool no_deep = awake || giii_power_locked(pm, GIII_LOCK_NO_DEEP);
        if (p->deep_after_s != 0 && off >= (int64_t)p->deep_after_s * 1000000) {
            if (no_deep) {
                pm->sleeps_blocked++;
            } else {
                pm->state = GIII_PWR_DEEP_SLEEP;
                act |= GIII_PWR_ACT_DEEP_SLEEP;
                return act;
            }
        }
        if (p->light_after_s != 0 && off >= (int64_t)p->light_after_s * 1000000) {
            if (awake) {
                pm->sleeps_blocked++;
            } else {
                act |=
                    GIII_PWR_ACT_LIGHT_SLEEP; /* state stays SCREEN_OFF: light sleep is per tick */
            }
        }
    }
    return act;
}

void giii_power_woke(giii_power_t *pm, uint8_t reason, int64_t now_us, int64_t epoch_s)
{
    giii_wake_entry_t *e = &pm->wakes[pm->wake_head];
    e->reason = reason;
    e->t_us = now_us;
    e->epoch_s = epoch_s;
    pm->wake_head = (uint8_t)((pm->wake_head + 1) % GIII_POWER_WAKE_LOG);
    pm->wake_count++;
    if (pm->state == GIII_PWR_DEEP_SLEEP || pm->state == GIII_PWR_LIGHT_SLEEP) {
        pm->state = GIII_PWR_SCREEN_OFF;
        pm->screen_off_us = now_us;
    }
    if (reason == GIII_WAKE_REASON_INPUT || reason == GIII_WAKE_REASON_POWER_KEY ||
        reason == GIII_WAKE_REASON_BOOT) {
        giii_power_activity(pm, now_us);
    }
}

const char *giii_wake_reason_name(uint8_t reason)
{
    static const char *const k[] = {"?",     "boot", "input",     "rtc",
                                    "timer", "vbus", "power_key", "other"};
    return reason < sizeof(k) / sizeof(k[0]) ? k[reason] : "?";
}
