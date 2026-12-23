/*
 * Power manager (#18): one place that decides dim / screen off / sleep from
 * idle time, wake locks and the battery, and records why it did so.
 *
 * Sleep never runs game code: before light or deep sleep apps are suspended
 * and woken by the OS (jobs, wake plan). Locks are owned and reclaimed with
 * their app. The battery percentage comes from the PMIC fuel gauge and is
 * marked uncalibrated: it is never turned into a "time left" figure.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_PWR_ACTIVE = 0,
    GIII_PWR_DIM = 1,
    GIII_PWR_SCREEN_OFF = 2,
    GIII_PWR_LIGHT_SLEEP = 3,
    GIII_PWR_DEEP_SLEEP = 4,
    GIII_PWR_SHUTDOWN = 5,
} giii_power_state_t;

typedef enum {
    GIII_LOCK_SCREEN = 1,      /* keep the screen on (video, reading) */
    GIII_LOCK_AWAKE = 2,       /* screen may go off, CPU stays up (music, recording, jobs) */
    GIII_LOCK_NO_DEEP = 3,     /* light sleep allowed, deep sleep not (BLE link, USB host) */
    GIII_LOCK_CRITICAL_IO = 4, /* save / install / USB transfer: no sleep, shutdown waits */
    GIII_LOCK_KIND_COUNT
} giii_lock_kind_t;

typedef struct {
    uint32_t dim_after_s;      /* 0 = never */
    uint32_t off_after_s;      /* 0 = never */
    uint32_t light_after_s;    /* 0 = never; counted from screen off */
    uint32_t deep_after_s;     /* 0 = never; counted from screen off */
    uint8_t dim_level;         /* backlight 1..255 while dimmed */
    uint8_t low_percent;       /* warn */
    uint8_t critical_percent;  /* save + stop updates + shut down */
    uint16_t critical_mv;      /* same, when the gauge is unknown */
    uint32_t shutdown_grace_s; /* from critical to shutdown */
} giii_power_policy_t;

/* Defaults and the range a distributed profile (#24) may choose from. */
void giii_power_policy_default(giii_power_policy_t *p);
giii_err_t giii_power_policy_check(const giii_power_policy_t *p, char *why, size_t why_len);

typedef struct {
    uint16_t mv;
    int8_t percent;  /* -1 unknown */
    bool calibrated; /* false: percent is a raw gauge estimate */
    bool charging;
    bool vbus;
    bool present;
} giii_battery_t;

#define GIII_PWR_ACT_DIM 0x0001
#define GIII_PWR_ACT_SCREEN_OFF 0x0002
#define GIII_PWR_ACT_SCREEN_ON 0x0004
#define GIII_PWR_ACT_LIGHT_SLEEP 0x0008
#define GIII_PWR_ACT_DEEP_SLEEP 0x0010
#define GIII_PWR_ACT_WARN_LOW 0x0020
#define GIII_PWR_ACT_SAVE_NOW 0x0040      /* critical: ask apps to save */
#define GIII_PWR_ACT_BLOCK_UPDATES 0x0080 /* critical: no installs / OTA */
#define GIII_PWR_ACT_ALLOW_UPDATES 0x0100
#define GIII_PWR_ACT_SHUTDOWN 0x0200
#define GIII_PWR_ACT_VBUS_LOST 0x0400
#define GIII_PWR_ACT_VBUS_ON 0x0800

typedef enum {
    GIII_WAKE_REASON_BOOT = 1,
    GIII_WAKE_REASON_INPUT = 2,
    GIII_WAKE_REASON_RTC = 3,
    GIII_WAKE_REASON_TIMER = 4,
    GIII_WAKE_REASON_VBUS = 5,
    GIII_WAKE_REASON_POWER_KEY = 6,
    GIII_WAKE_REASON_OTHER = 7,
} giii_wake_reason_t;

#define GIII_POWER_LOCKS 16
#define GIII_POWER_WAKE_LOG 16

typedef struct {
    bool used;
    uint8_t kind;
    uint8_t gen;
    giii_owner_t owner;
    char reason[16];
    int64_t since_us;
} giii_power_lock_t;

typedef struct {
    giii_owner_t owner;
    int64_t held_us[GIII_LOCK_KIND_COUNT]; /* lock time, the battery-cost proxy we can measure */
} giii_power_usage_t;

typedef struct {
    uint8_t reason;
    int64_t t_us;
    int64_t epoch_s;
} giii_wake_entry_t;

typedef struct {
    giii_power_policy_t policy;
    uint8_t state;
    int64_t last_activity_us;
    int64_t screen_off_us;
    giii_power_lock_t locks[GIII_POWER_LOCKS];
    giii_power_usage_t usage[GIII_POWER_LOCKS];
    bool low_warned;
    bool critical;
    int64_t critical_since_us;
    bool vbus;
    bool vbus_known;
    giii_battery_t battery;
    giii_wake_entry_t wakes[GIII_POWER_WAKE_LOG];
    uint8_t wake_head;
    uint32_t wake_count;
    uint32_t sleeps_blocked; /* sleeps the policy wanted but a lock prevented */
} giii_power_t;

void giii_power_init(giii_power_t *pm, int64_t now_us);
giii_err_t giii_power_set_policy(giii_power_t *pm, const giii_power_policy_t *p, char *why,
                                 size_t why_len);

/* Input, a notification shown, the lid... anything the owner did. Returns actions (screen on). */
uint32_t giii_power_activity(giii_power_t *pm, int64_t now_us);
giii_err_t giii_power_lock(giii_power_t *pm, giii_owner_t owner, uint8_t kind, const char *reason,
                           int64_t now_us, uint16_t *out);
giii_err_t giii_power_unlock(giii_power_t *pm, giii_owner_t owner, uint16_t lock, int64_t now_us);
uint16_t giii_power_release_owner(giii_power_t *pm, giii_owner_t owner, int64_t now_us);
bool giii_power_locked(const giii_power_t *pm, uint8_t kind);

/* Evaluates idle, locks and the battery; returns GIII_PWR_ACT_* to carry out. */
uint32_t giii_power_tick(giii_power_t *pm, int64_t now_us, const giii_battery_t *bat);
/* After a sleep ends (or at boot): records why we woke. */
void giii_power_woke(giii_power_t *pm, uint8_t reason, int64_t now_us, int64_t epoch_s);
const giii_power_usage_t *giii_power_usage_of(const giii_power_t *pm, giii_owner_t owner);
const char *giii_wake_reason_name(uint8_t reason);

#ifdef __cplusplus
}
#endif
