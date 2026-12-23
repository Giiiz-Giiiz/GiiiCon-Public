/* Supervisor acceptance tests for #5, run against the fake platform. */
#include "giii/core/supervisor.h"
#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii_test.h"

/* Scriptable fake runtime: per-app behaviour lives in desc->image. */
typedef struct {
    int events[256];
    int fail_on_type; /* return fail_err when this event type arrives */
    giii_err_t fail_err;
    bool hang_on_stop; /* return GIII_ERR_AGAIN for STOP and never acknowledge */
    int leak_handles;  /* allocate this many handles on START and never free them */
    giii_supervisor_t *sup;
    int destroyed;
} behaviour_t;

static int interrupts;
static bool interrupt_ok = true;

static giii_err_t rt_create(void *ctx, giii_app_instance_t *inst, void **state)
{
    (void)ctx;
    *state = (void *)inst->desc->image;
    return GIII_OK;
}

static giii_err_t rt_deliver(void *ctx, giii_app_instance_t *inst, void *state,
                             const giii_event_t *ev)
{
    (void)ctx;
    behaviour_t *b = state;
    b->events[ev->type & 0xff]++;
    if (ev->type == GIII_EVT_START) {
        for (int i = 0; i < b->leak_handles; i++) {
            giii_handle_t h;
            giii_htable_alloc(&b->sup->handles, GIII_HTYPE_TIMER, inst->id, NULL, &h);
        }
    }
    if (b->fail_on_type != 0 && ev->type == b->fail_on_type) {
        return b->fail_err;
    }
    if (ev->type == GIII_EVT_STOP && b->hang_on_stop) {
        return GIII_ERR_AGAIN;
    }
    return GIII_OK;
}

static giii_err_t rt_interrupt(void *ctx, giii_app_instance_t *inst, void *state)
{
    (void)ctx;
    (void)inst;
    (void)state;
    interrupts++;
    return interrupt_ok ? GIII_OK : GIII_ERR_UNSUPPORTED;
}

static void rt_destroy(void *ctx, giii_app_instance_t *inst, void *state)
{
    (void)ctx;
    (void)inst;
    ((behaviour_t *)state)->destroyed++;
}

static const giii_runtime_t vm_rt = {
    .name = "fake-vm",
    .isolated = true,
    .interruptible = true,
    .create = rt_create,
    .deliver = rt_deliver,
    .interrupt = rt_interrupt,
    .destroy = rt_destroy,
};
static const giii_runtime_t native_rt = {
    .name = "fake-native",
    .create = rt_create,
    .deliver = rt_deliver,
    .destroy = rt_destroy,
};

static giii_platform_fake_t fake;
static giii_platform_t platform;
static giii_supervisor_t sup;
static giii_app_instance_t apps[6];
static int reboots;
static giii_owner_t reboot_culprit;
static int svc_exit_calls, svc_revoke_calls;

static void on_reboot(void *ctx, giii_owner_t culprit, giii_err_t reason)
{
    (void)ctx;
    (void)reason;
    reboots++;
    reboot_culprit = culprit;
}

static giii_feature_status_t features(void *ctx, const char *f)
{
    (void)ctx;
    if (strcmp(f, "camera") == 0) {
        return GIII_FEATURE_SUPPORTED;
    }
    if (strcmp(f, "sd") == 0) {
        return GIII_FEATURE_UNAVAILABLE;
    }
    return GIII_FEATURE_UNSUPPORTED;
}

static uint32_t grant_all(void *ctx, const giii_app_desc_t *d)
{
    (void)ctx;
    return d->permissions;
}

static void svc_exit(void *ctx, giii_owner_t o)
{
    (void)ctx;
    (void)o;
    svc_exit_calls++;
}

static void svc_revoke(void *ctx, giii_owner_t o, uint32_t perms)
{
    (void)ctx;
    (void)o;
    if (perms & GIII_PERM_CAMERA) {
        svc_revoke_calls++;
    }
}

static const giii_service_header_t svc_ops = {.struct_size = sizeof(giii_service_header_t),
                                              .major = 1};

static behaviour_t shell_b, game_b, other_b;
static const char *const share_actions[] = {"share.image", NULL};
static giii_app_desc_t shell_d, game_d, other_d;

static void setup(void)
{
    giii_platform_fake_init(&fake, &platform);
    fake.auto_advance_us = 10;
    giii_supervisor_config_t cfg = {
        .platform = &platform,
        .max_apps = 6,
        .mem_pool_bytes = 1000000,
        .mem_reserve_bytes = 100000,
        .stop_deadline_us = 500000,
        .slow_handler_us = 100000,
        .events_per_round = 4,
        .feature_query = features,
        .request_safe_reboot = on_reboot,
        .permissions_for = grant_all,
    };
    CHECK(giii_sup_init(&sup, &cfg, apps) == GIII_OK);
    CHECK(giii_sup_add_runtime(&sup, &vm_rt) == GIII_OK);
    CHECK(giii_sup_add_runtime(&sup, &native_rt) == GIII_OK);
    giii_resource_desc_t cam = {.name = "camera", .max_holders = 1};
    giii_resource_id_t id;
    giii_arbiter_register(&sup.arbiter, &cam, &id);
    giii_service_desc_t svc = {.name = "giii.test",
                               .ops = &svc_ops,
                               .on_owner_exit = svc_exit,
                               .on_permission_revoked = svc_revoke};
    giii_registry_add(&sup.services, &svc);
    reboots = 0;
    interrupts = 0;
    interrupt_ok = true;
    svc_exit_calls = svc_revoke_calls = 0;

    memset(&shell_b, 0, sizeof(shell_b));
    memset(&game_b, 0, sizeof(game_b));
    memset(&other_b, 0, sizeof(other_b));
    shell_b.sup = game_b.sup = other_b.sup = &sup;
    shell_d = (giii_app_desc_t){.id = "dev.giiicon.shell",
                                .sdk_min = GIII_SDK_VERSION,
                                .runtime = "fake-vm",
                                .mem_min = 50000,
                                .is_shell = true,
                                .image = &shell_b};
    game_d = (giii_app_desc_t){.id = "dev.example.game",
                               .sdk_min = GIII_SDK_VERSION,
                               .runtime = "fake-vm",
                               .mem_request = 400000,
                               .mem_min = 100000,
                               .permissions = GIII_PERM_CAMERA,
                               .image = &game_b};
    other_d = (giii_app_desc_t){.id = "dev.example.other",
                                .sdk_min = GIII_SDK_VERSION,
                                .runtime = "fake-vm",
                                .mem_min = 10000,
                                .intent_actions = share_actions,
                                .image = &other_b};
}

static giii_owner_t launch(const giii_app_desc_t *d, bool fg)
{
    giii_owner_t id = GIII_OWNER_NONE;
    char why[128];
    giii_err_t err = giii_sup_launch(&sup, d, fg, &id, why, sizeof(why));
    if (err != GIII_OK) {
        fprintf(stderr, "launch %s failed: %s (%s)\n", d->id, giii_err_name(err), why);
    }
    CHECK(err == GIII_OK);
    return id;
}

static uint8_t state_of(giii_owner_t id)
{
    return giii_sup_app(&sup, id)->state;
}

static void test_normal_lifecycle_and_home(void)
{
    setup();
    giii_owner_t shell = launch(&shell_d, true);
    giii_owner_t game = launch(&game_d, true);
    giii_sup_tick(&sup);
    CHECK(sup.foreground == game);
    CHECK(game_b.events[GIII_EVT_START] == 1 && game_b.events[GIII_EVT_FOREGROUND] == 1);
    CHECK(state_of(shell) == GIII_APP_SUSPENDED); /* shell is suspended behind the game */

    CHECK(giii_sup_home(&sup) == GIII_OK);
    giii_sup_tick(&sup);
    CHECK(sup.foreground == shell);
    CHECK(state_of(game) == GIII_APP_SUSPENDED); /* no background permission */
    CHECK(shell_b.events[GIII_EVT_RESUME] == 1);

    CHECK(giii_sup_bring_to_front(&sup, game) == GIII_OK);
    giii_sup_tick(&sup);
    CHECK(sup.foreground == game && state_of(shell) == GIII_APP_SUSPENDED);

    CHECK(giii_sup_stop(&sup, game, GIII_OK) == GIII_OK);
    giii_sup_tick(&sup);
    giii_sup_tick(&sup);
    CHECK(state_of(game) == GIII_APP_STOPPED && game_b.destroyed == 1);
    CHECK(sup.foreground == shell); /* the shell returns after the game exits */
    CHECK(svc_exit_calls >= 1);
}

static void test_cancel_while_starting(void)
{
    setup();
    launch(&shell_d, true);
    giii_owner_t game = launch(&game_d, true);
    CHECK(giii_sup_stop(&sup, game, GIII_ERR_CANCELLED) == GIII_OK); /* before any tick */
    giii_sup_tick(&sup);
    CHECK(state_of(game) == GIII_APP_STOPPED);
    CHECK(sup.mem_committed == 50000);
}

static void test_exception_reclaims_leases(void)
{
    setup();
    launch(&shell_d, true);
    giii_owner_t game = launch(&game_d, true);
    giii_handle_t lease;
    giii_lease_result_t r;
    CHECK(giii_sup_acquire(&sup, game, "camera", 0, &lease, &r) == GIII_OK);
    game_b.fail_on_type = GIII_EVT_USER;
    game_b.fail_err = GIII_ERR_CORRUPT; /* trap inside the app */
    giii_event_t ev = {.type = GIII_EVT_USER};
    giii_sup_post(&sup, game, &ev);
    giii_sup_tick(&sup);
    CHECK(state_of(game) == GIII_APP_FAILED);
    CHECK(giii_sup_app(&sup, game)->exit_reason == GIII_ERR_CORRUPT);
    CHECK(giii_arbiter_count_owner(&sup.arbiter, game) == 0);
    CHECK(giii_log_find_last(&sup.log, GIII_LC_APP_FAULT, game) != NULL);
}

static void test_oom_quota_and_negotiation(void)
{
    setup();
    launch(&shell_d, true);
    giii_owner_t game = launch(&game_d, true);
    giii_app_instance_t *a = giii_sup_app(&sup, game);
    CHECK(a->mem_granted == 400000);
    CHECK(giii_sup_mem_charge(&sup, game, 300000) == GIII_OK);
    CHECK(giii_sup_mem_charge(&sup, game, 200000) == GIII_ERR_QUOTA);
    giii_sup_mem_uncharge(&sup, game, 300000);
    CHECK(a->mem_used == 0 && a->mem_peak == 300000);

    /* A second large app gets what is left (pool - reserve - committed), not its request. */
    giii_app_desc_t big = game_d;
    big.id = "dev.example.big";
    big.mem_request = 900000;
    big.mem_min = 200000;
    giii_owner_t id;
    char why[128];
    CHECK(giii_sup_launch(&sup, &big, false, &id, why, sizeof(why)) == GIII_OK);
    CHECK(giii_sup_app(&sup, id)->mem_granted == 1000000 - 100000 - 50000 - 400000);
    giii_app_desc_t huge = big;
    huge.id = "dev.example.huge";
    huge.mem_min = 300000;
    CHECK(giii_sup_launch(&sup, &huge, false, &id, why, sizeof(why)) == GIII_ERR_QUOTA);
    CHECK_CONTAINS(why, "needs 300000 bytes of memory, 0 available");

    /* OOM inside the app is a fault and frees its budget. */
    game_b.fail_on_type = GIII_EVT_USER;
    game_b.fail_err = GIII_ERR_NO_MEM;
    giii_event_t ev = {.type = GIII_EVT_USER};
    giii_sup_post(&sup, game, &ev);
    giii_sup_tick(&sup);
    CHECK(state_of(game) == GIII_APP_FAILED);
    CHECK(sup.mem_committed == 50000 + 450000);
}

static void test_permission_revocation(void)
{
    setup();
    launch(&shell_d, true);
    giii_owner_t game = launch(&game_d, true);
    CHECK(giii_sup_has_perm(&sup, game, GIII_PERM_CAMERA));
    CHECK(!giii_sup_has_perm(&sup, game, GIII_PERM_MICROPHONE)); /* not requested */
    CHECK(giii_sup_revoke(&sup, game, GIII_PERM_CAMERA) == GIII_OK);
    giii_sup_tick(&sup);
    CHECK(!giii_sup_has_perm(&sup, game, GIII_PERM_CAMERA));
    CHECK(svc_revoke_calls == 1);
    CHECK(game_b.events[GIII_EVT_PERMISSION_CHANGED] == 1);
    CHECK(giii_sup_grant(&sup, game, GIII_PERM_SYSTEM) == GIII_ERR_DENIED);
}

static void test_infinite_loop_interruptible_vm(void)
{
    setup();
    launch(&shell_d, true);
    giii_owner_t game = launch(&game_d, true);
    game_b.hang_on_stop = true;
    giii_sup_stop(&sup, game, GIII_OK);
    giii_sup_tick(&sup);
    CHECK(state_of(game) == GIII_APP_STOPPING);
    fake.now_us += 600000; /* past the cooperative deadline */
    giii_sup_tick(&sup);
    CHECK(interrupts == 1 && state_of(game) == GIII_APP_STOPPED);
    CHECK(giii_sup_app(&sup, game)->exit_reason == GIII_ERR_TIMEOUT);
    CHECK(reboots == 0);
    CHECK(sup.foreground != game);
}

static void test_hung_native_requests_safe_reboot(void)
{
    setup();
    launch(&shell_d, true);
    giii_app_desc_t nat = game_d;
    nat.runtime = "fake-native";
    giii_owner_t id = launch(&nat, true);
    game_b.hang_on_stop = true;
    giii_sup_stop(&sup, id, GIII_OK);
    giii_sup_tick(&sup);
    fake.now_us += 600000;
    giii_sup_tick(&sup);
    CHECK(interrupts == 0);
    CHECK(reboots == 1 && reboot_culprit == id);
    CHECK(state_of(id) == GIII_APP_FAILED);
    CHECK(giii_log_find_last(&sup.log, GIII_LC_SAFE_REBOOT, id) != NULL);
}

static void test_repeated_switching_does_not_leak(void)
{
    setup();
    launch(&shell_d, true);
    giii_sup_tick(&sup);
    uint16_t handles0 = sup.handles.used;
    uint32_t mem0 = sup.mem_committed;
    game_b.leak_handles = 3; /* a sloppy app that never frees its timers */
    for (int i = 0; i < 200; i++) {
        giii_owner_t game = launch(&game_d, true);
        giii_handle_t lease;
        giii_lease_result_t r;
        giii_sup_acquire(&sup, game, "camera", 0, &lease, &r);
        giii_sup_tick(&sup);
        giii_sup_home(&sup);
        giii_sup_tick(&sup);
        giii_sup_stop(&sup, game, GIII_OK);
        giii_sup_tick(&sup);
        giii_sup_tick(&sup);
        CHECK(state_of(game) == GIII_APP_STOPPED);
    }
    CHECK(sup.handles.used == handles0);
    CHECK(sup.mem_committed == mem0);
    CHECK(giii_arbiter_count_owner(&sup.arbiter, 2) == 0);
    CHECK(giii_sup_app(&sup, 2)->launches == 200); /* same slot reused */
    CHECK(giii_log_find_last(&sup.log, GIII_LC_LEAK_RECLAIMED, GIII_OWNER_NONE) != NULL);
}

static void test_camera_conflict_waits_instead_of_stealing(void)
{
    setup();
    launch(&shell_d, true);
    giii_owner_t game = launch(&game_d, true);
    giii_app_desc_t cam2 = other_d;
    cam2.permissions = GIII_PERM_CAMERA;
    giii_owner_t other = launch(&cam2, false);
    giii_handle_t l1, l2;
    giii_lease_result_t r;
    CHECK(giii_sup_acquire(&sup, game, "camera", 0, &l1, &r) == GIII_OK);
    CHECK(giii_sup_acquire(&sup, other, "camera", 0, &l2, &r) == GIII_ERR_BUSY);
    CHECK(r.busy_owner == game);
    CHECK(giii_sup_acquire(&sup, other, "camera", GIII_LEASE_WAIT, &l2, &r) == GIII_OK);
    CHECK(r.state == GIII_LEASE_QUEUED);
    /* Background apps cannot preempt the foreground app. */
    giii_handle_t l3;
    giii_arbiter_release(&sup.arbiter, l2, other);
    CHECK(giii_sup_acquire(&sup, other, "camera", GIII_LEASE_PREEMPT | GIII_LEASE_WAIT, &l3, &r) ==
          GIII_OK);
    CHECK(r.state == GIII_LEASE_QUEUED);
    giii_sup_stop(&sup, game, GIII_OK);
    giii_sup_tick(&sup);
    giii_sup_tick(&sup);
    CHECK(other_b.events[GIII_EVT_LEASE_GRANTED] == 1);
    CHECK(giii_arbiter_holds(&sup.arbiter, l3, other, 0));
    CHECK(game_b.events[GIII_EVT_LEASE_REVOKED] == 0);
}

static void test_event_flood_does_not_starve_others(void)
{
    setup();
    giii_owner_t shell = launch(&shell_d, true);
    giii_app_desc_t bg = game_d;
    bg.background = true;
    giii_owner_t game = launch(&bg, true);
    giii_sup_grant(&sup, game, GIII_PERM_BACKGROUND);
    giii_sup_tick(&sup);
    for (int i = 0; i < 5000; i++) {
        giii_event_t ev = {.type = GIII_EVT_USER, .a = i};
        giii_sup_post(&sup, game, &ev);
    }
    giii_sup_home(&sup);
    giii_event_t ui = {.type = GIII_EVT_INPUT, .a = 1};
    giii_sup_post(&sup, shell, &ui);
    giii_sup_tick(&sup);
    CHECK(sup.foreground == shell);
    CHECK(shell_b.events[GIII_EVT_INPUT & 0xff] == 1); /* delivered on the very next tick */
    CHECK(game_b.events[GIII_EVT_BACKGROUND] == 1);    /* system event survived the flood */
    CHECK(game_b.events[GIII_EVT_USER & 0xff] <= 4);   /* per-round fairness budget */
    giii_sup_diag_t d;
    giii_sup_diag(&sup, &d);
    CHECK(d.events_dropped_total > 0 && d.foreground == shell);
}

static void test_incompatible_and_missing_features_refused(void)
{
    setup();
    char why[128];
    giii_owner_t id;
    giii_app_desc_t d = game_d;
    d.sdk_min = GIII_SDK_VERSION + 1;
    CHECK(giii_sup_launch(&sup, &d, true, &id, why, sizeof(why)) == GIII_ERR_INCOMPATIBLE);
    CHECK_CONTAINS(why, "app needs SDK");
    d.sdk_min = (GIII_SDK_VERSION_MAJOR + 1u) << 16;
    CHECK(giii_sup_launch(&sup, &d, true, &id, why, sizeof(why)) == GIII_ERR_INCOMPATIBLE);
    d = game_d;
    d.runtime = "lua";
    CHECK(giii_sup_launch(&sup, &d, true, &id, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "runtime lua is not installed");
    static const char *const need_gps[] = {"camera", "gps", NULL};
    d = game_d;
    d.required_features = need_gps;
    CHECK(giii_sup_launch(&sup, &d, true, &id, why, sizeof(why)) == GIII_ERR_UNSUPPORTED);
    CHECK_CONTAINS(why, "gps");
    static const char *const need_sd[] = {"sd", NULL};
    d.required_features = need_sd;
    CHECK(giii_sup_launch(&sup, &d, true, &id, why, sizeof(why)) == GIII_ERR_UNAVAILABLE);
    d = game_d;
    d.permissions = GIII_PERM_SYSTEM;
    CHECK(giii_sup_launch(&sup, &d, true, &id, why, sizeof(why)) == GIII_ERR_DENIED);
    CHECK(giii_log_find_last(&sup.log, GIII_LC_LAUNCH_REFUSED, GIII_OWNER_OS) != NULL);
}

static void test_intents_carry_unforgeable_sender(void)
{
    setup();
    launch(&shell_d, true);
    giii_owner_t game = launch(&game_d, true);
    giii_owner_t other = launch(&other_d, false);
    CHECK(giii_sup_send_intent(&sup, game, other, "share.image", "image/rgb565", "abc", 3, 0) ==
          GIII_OK);
    CHECK(giii_sup_send_intent(&sup, game, other, "exec.anything", "x", NULL, 0, 0) ==
          GIII_ERR_DENIED);
    CHECK(giii_sup_send_intent(&sup, other, game, "share.image", "x", NULL, 0, 0) ==
          GIII_ERR_DENIED); /* game accepts no intents */
    uint8_t big[300] = {0};
    CHECK(giii_sup_send_intent(&sup, game, other, "share.image", "x", big, sizeof(big), 0) ==
          GIII_ERR_OVERFLOW);
    giii_sup_tick(&sup);
    CHECK(other_b.events[GIII_EVT_INTENT] == 1);
    /* Find the handle from the event the runtime saw: read via the record table. */
    giii_handle_t h = sup.intents[0].handle;
    const giii_intent_rec_t *rec;
    CHECK(giii_sup_read_intent(&sup, game, h, &rec) == GIII_ERR_STALE_HANDLE); /* not receiver */
    CHECK(giii_sup_read_intent(&sup, other, h, &rec) == GIII_OK);
    CHECK(rec->sender == game && (rec->sender_perms & GIII_PERM_CAMERA) && rec->len == 3);
    CHECK(giii_sup_done_intent(&sup, other, h) == GIII_OK);
    CHECK(giii_sup_read_intent(&sup, other, h, &rec) == GIII_ERR_STALE_HANDLE);
}

static void test_illegal_transitions(void)
{
    CHECK(!giii_app_transition_allowed(GIII_APP_STOPPED, GIII_APP_FOREGROUND));
    CHECK(!giii_app_transition_allowed(GIII_APP_INSTALLED, GIII_APP_FOREGROUND));
    CHECK(giii_app_transition_allowed(GIII_APP_SUSPENDED, GIII_APP_STOPPING));
    setup();
    launch(&shell_d, true);
    giii_owner_t game = launch(&game_d, true);
    CHECK(giii_sup_resume(&sup, game, true) == GIII_ERR_STATE);
    CHECK(giii_sup_stopped(&sup, game) == GIII_ERR_STATE);
    CHECK(strcmp(giii_app_state_name(GIII_APP_SUSPENDING), "suspending") == 0);
}

int main(void)
{
    RUN(test_normal_lifecycle_and_home);
    RUN(test_cancel_while_starting);
    RUN(test_exception_reclaims_leases);
    RUN(test_oom_quota_and_negotiation);
    RUN(test_permission_revocation);
    RUN(test_infinite_loop_interruptible_vm);
    RUN(test_hung_native_requests_safe_reboot);
    RUN(test_repeated_switching_does_not_leak);
    RUN(test_camera_conflict_waits_instead_of_stealing);
    RUN(test_event_flood_does_not_starve_others);
    RUN(test_incompatible_and_missing_features_refused);
    RUN(test_intents_carry_unforgeable_sender);
    RUN(test_illegal_transitions);
    TEST_EXIT();
}
