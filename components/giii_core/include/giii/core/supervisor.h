/*
 * Supervisor: owns app instances, their lifecycle, budgets, event delivery,
 * HOME handling and resource reclamation (#5).
 *
 * Single-threaded by design: every call happens on the supervisor task (the
 * device port forwards calls from other tasks through a queue). This keeps the
 * logic deterministic and testable with the fake platform.
 */
#pragma once

#include "giii/core/arbiter.h"
#include "giii/core/event.h"
#include "giii/core/handle.h"
#include "giii/core/log.h"
#include "giii/core/request.h"
#include "giii/core/service.h"
#include "giii/platform.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_APP_INSTALLED = 0,
    GIII_APP_STARTING,
    GIII_APP_FOREGROUND,
    GIII_APP_BACKGROUND,
    GIII_APP_SUSPENDING,
    GIII_APP_SUSPENDED,
    GIII_APP_STOPPING,
    GIII_APP_STOPPED,
    GIII_APP_FAILED,
    GIII_APP_STATE_COUNT,
} giii_app_state_t;

const char *giii_app_state_name(giii_app_state_t s);
bool giii_app_transition_allowed(giii_app_state_t from, giii_app_state_t to);

/* Permission groups (#6): coarse, granted per app, revocable at any time. */
typedef enum {
    GIII_PERM_CAMERA = 1u << 0,
    GIII_PERM_MICROPHONE = 1u << 1,
    GIII_PERM_NETWORK = 1u << 2,
    GIII_PERM_BLUETOOTH = 1u << 3,
    GIII_PERM_EXTERNAL_BUS = 1u << 4,
    GIII_PERM_BACKGROUND = 1u << 5,
    GIII_PERM_SHARED_FILES = 1u << 6,
    GIII_PERM_HID_OUTPUT = 1u << 7,
    GIII_PERM_EXPERIMENTAL_API = 1u << 8,
    GIII_PERM_NATIVE = 1u << 9,
    GIII_PERM_SYSTEM = 1u << 31, /* OS components only; never from a manifest */
} giii_perm_t;

typedef struct giii_app_instance giii_app_instance_t;
typedef struct giii_supervisor giii_supervisor_t;

/* What the package manager hands to the supervisor after validation (#8). */
typedef struct {
    const char *id;
    const char *publisher;
    const char *publisher_key; /* key fingerprint, or "local:<project>" for unsigned builds */
    uint8_t origin;            /* giii_origin_t (#6): builtin / official / usb / dev project */
    uint32_t sdk_min;          /* GIII_SDK_VERSION encoding */
    const char *runtime;       /* must match a registered runtime adapter */
    const char *entry;
    uint32_t mem_request; /* bytes the app would like */
    uint32_t mem_min;     /* bytes it cannot run without */
    uint32_t permissions; /* requested giii_perm_t bits */
    const char *const *required_features;
    const char *const *intent_actions; /* actions this app accepts */
    bool background;                   /* keeps running when not in the foreground */
    bool is_shell;
    const void *image;
    size_t image_size;
} giii_app_desc_t;

/* Runtime adapter (#9 WASM, #10 Lua, #11 native ELF, builtin C). */
typedef struct {
    const char *name;
    bool isolated;      /* VM bounds-checks app memory */
    bool interruptible; /* can be stopped safely while running app code */
    giii_err_t (*validate)(void *ctx, const giii_app_desc_t *app, char *why, size_t why_len);
    giii_err_t (*create)(void *ctx, giii_app_instance_t *inst, void **state);
    /*
     * Runs the app's handler for one event, or hands it to the app's own task.
     * GIII_OK: handled (returning from STOP/SUSPEND acknowledges them).
     * GIII_ERR_AGAIN: accepted asynchronously; the app acknowledges later via
     * giii_sup_stopped(). Any other error is treated as a fault of the app.
     */
    giii_err_t (*deliver)(void *ctx, giii_app_instance_t *inst, void *state,
                          const giii_event_t *ev);
    giii_err_t (*interrupt)(void *ctx, giii_app_instance_t *inst, void *state);
    void (*destroy)(void *ctx, giii_app_instance_t *inst, void *state);
    void *ctx;
} giii_runtime_t;

typedef enum {
    GIII_FEATURE_SUPPORTED = 0,
    GIII_FEATURE_UNAVAILABLE = 1, /* present but failed / missing card / disabled */
    GIII_FEATURE_UNSUPPORTED = 2, /* not on this board / OS */
} giii_feature_status_t;

typedef giii_feature_status_t (*giii_feature_query_fn)(void *ctx, const char *feature);

#define GIII_SUP_QUEUE_LEN 32
#define GIII_SUP_QUEUE_RESERVED 8
#define GIII_SUP_MAX_RUNTIMES 6 /* builtin, wasm, lua, native-elf, and two for extensions */

struct giii_app_instance {
    giii_owner_t id;
    uint8_t state; /* giii_app_state_t */
    bool used;
    uint32_t launches; /* here, not below: no padding before the pointers */
    const giii_app_desc_t *desc;
    const giii_runtime_t *runtime;
    void *rt_state;
    uint32_t perms_granted;
    uint32_t mem_granted;
    uint32_t mem_used;
    uint32_t mem_peak;
    int64_t state_since_us;
    int64_t stop_deadline_us;
    giii_err_t exit_reason;
    uint32_t events_delivered;
    int64_t handler_us_total;
    int64_t handler_us_max;
    giii_equeue_t queue;
    giii_event_t queue_buf[GIII_SUP_QUEUE_LEN];
};

typedef struct {
    const giii_platform_t *platform;
    uint16_t max_apps;
    uint32_t mem_pool_bytes;    /* total budget available for apps (negotiated) */
    uint32_t mem_reserve_bytes; /* kept for the OS / shell */
    int64_t stop_deadline_us;   /* cooperative stop window before escalation */
    int64_t slow_handler_us;    /* log handlers slower than this */
    uint16_t events_per_round;  /* ordinary events per app per tick (fairness) */
    giii_feature_query_fn feature_query;
    void *feature_ctx;
    /* Native code that ignored stop cannot be reclaimed safely: reboot instead. */
    void (*request_safe_reboot)(void *ctx, giii_owner_t culprit, giii_err_t reason);
    void *reboot_ctx;
    /* Trust layer (#6): which requested permissions this app actually gets. */
    uint32_t (*permissions_for)(void *ctx, const giii_app_desc_t *desc);
    void *perm_ctx;
} giii_supervisor_config_t;

typedef struct {
    bool used;
    giii_owner_t sender;
    uint32_t sender_perms;
    giii_owner_t receiver;
    char action[32];
    char type[32];
    uint16_t len;
    uint8_t data[256];
    int64_t expires_us;
    giii_handle_t handle;
} giii_intent_rec_t;

#define GIII_SUP_MAX_INTENTS 8
#define GIII_SUP_HANDLES 256
#define GIII_SUP_RESOURCES 24
#define GIII_SUP_LEASES 48
#define GIII_SUP_REQUESTS 32
#define GIII_SUP_SERVICES 24
#define GIII_SUP_LOG 64

struct giii_supervisor {
    giii_supervisor_config_t cfg;
    giii_app_instance_t *apps; /* cfg.max_apps entries, index = id - 1 */
    giii_owner_t foreground;
    giii_owner_t shell;
    uint16_t rr_next;
    uint32_t mem_committed;
    const giii_runtime_t *runtimes[GIII_SUP_MAX_RUNTIMES];
    uint8_t runtime_count;
    giii_htable_t handles;
    giii_handle_slot_t handle_slots[GIII_SUP_HANDLES];
    giii_arbiter_t arbiter;
    giii_resource_rec_t resources[GIII_SUP_RESOURCES];
    giii_lease_rec_t leases[GIII_SUP_LEASES];
    giii_requests_t requests;
    giii_request_rec_t request_recs[GIII_SUP_REQUESTS];
    giii_registry_t services;
    giii_service_desc_t service_items[GIII_SUP_SERVICES];
    giii_intent_rec_t intents[GIII_SUP_MAX_INTENTS];
    giii_log_t log;
    giii_log_rec_t log_recs[GIII_SUP_LOG];
};

giii_err_t giii_sup_init(giii_supervisor_t *s, const giii_supervisor_config_t *cfg,
                         giii_app_instance_t *apps);
giii_err_t giii_sup_add_runtime(giii_supervisor_t *s, const giii_runtime_t *rt);

/* Validates, negotiates resources and starts an app. `why` explains refusals. */
giii_err_t giii_sup_launch(giii_supervisor_t *s, const giii_app_desc_t *desc, bool foreground,
                           giii_owner_t *out, char *why, size_t why_len);
/* Cooperative stop: STOP event now, escalation after cfg.stop_deadline_us. */
giii_err_t giii_sup_stop(giii_supervisor_t *s, giii_owner_t id, giii_err_t reason);
/* The app acknowledged STOP (runtime calls this when the handler returned). */
giii_err_t giii_sup_stopped(giii_supervisor_t *s, giii_owner_t id);
/* Crash / trap / OOM detected by the runtime: reclaim everything, mark FAILED. */
giii_err_t giii_sup_fault(giii_supervisor_t *s, giii_owner_t id, giii_err_t reason);
giii_err_t giii_sup_bring_to_front(giii_supervisor_t *s, giii_owner_t id);
/* Reserved HOME: always reaches the shell, whatever the foreground app does. */
giii_err_t giii_sup_home(giii_supervisor_t *s);
giii_err_t giii_sup_suspend(giii_supervisor_t *s, giii_owner_t id);
giii_err_t giii_sup_resume(giii_supervisor_t *s, giii_owner_t id, bool foreground);

giii_err_t giii_sup_post(giii_supervisor_t *s, giii_owner_t id, const giii_event_t *ev);
/* Expires requests, enforces stop deadlines and delivers events fairly. */
void giii_sup_tick(giii_supervisor_t *s);

/* Memory accounting used by runtime adapters and services on behalf of an app. */
giii_err_t giii_sup_mem_charge(giii_supervisor_t *s, giii_owner_t id, uint32_t bytes);
void giii_sup_mem_uncharge(giii_supervisor_t *s, giii_owner_t id, uint32_t bytes);

bool giii_sup_has_perm(const giii_supervisor_t *s, giii_owner_t id, uint32_t perm);
giii_err_t giii_sup_grant(giii_supervisor_t *s, giii_owner_t id, uint32_t perms);
giii_err_t giii_sup_revoke(giii_supervisor_t *s, giii_owner_t id, uint32_t perms);

/* Lease helpers that apply the owner's priority class (apps cannot self-elevate). */
giii_err_t giii_sup_acquire(giii_supervisor_t *s, giii_owner_t id, const char *resource,
                            uint8_t flags, giii_handle_t *lease, giii_lease_result_t *result);

/* IPC: the sender identity is filled in by the supervisor and cannot be forged. */
giii_err_t giii_sup_send_intent(giii_supervisor_t *s, giii_owner_t sender, giii_owner_t target,
                                const char *action, const char *type, const void *data,
                                uint16_t len, int64_t ttl_us);
giii_err_t giii_sup_read_intent(giii_supervisor_t *s, giii_owner_t receiver, giii_handle_t h,
                                const giii_intent_rec_t **out);
giii_err_t giii_sup_done_intent(giii_supervisor_t *s, giii_owner_t receiver, giii_handle_t h);

giii_app_instance_t *giii_sup_app(giii_supervisor_t *s, giii_owner_t id);

typedef struct {
    uint16_t apps_running;
    uint16_t handles_used;
    uint16_t handles_high_water;
    uint32_t mem_committed;
    uint32_t mem_pool;
    uint32_t events_dropped_total;
    giii_owner_t foreground;
} giii_sup_diag_t;

void giii_sup_diag(const giii_supervisor_t *s, giii_sup_diag_t *out);

#ifdef __cplusplus
}
#endif
