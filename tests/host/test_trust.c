#include "giii/platform_fake.h"
#include "giii/sdk.h"
#include "giii/storage/memfs.h"
#include "giii/trust.h"
#include "giii_test.h"

static giii_trust_t t;

static giii_identity_t id(giii_origin_t o, const char *key, const char *pkg)
{
    giii_identity_t w;
    giii_identity_make(&w, o, key, pkg);
    return w;
}

static void test_low_impact_never_prompts_and_consent_is_grouped(void)
{
    giii_trust_init(&t, NULL);
    giii_identity_t game = id(GIII_ORIGIN_LOCAL, "local:game", "dev.me.game");
    giii_trust_decision_t d = giii_trust_evaluate(&t, &game, 0);
    CHECK(d.granted == 0 && d.needs_consent == 0); /* graphics/sound/sensors need nothing */
    d = giii_trust_evaluate(&t, &game, GIII_PERM_CAMERA | GIII_PERM_BLUETOOTH);
    CHECK(d.needs_consent == (GIII_PERM_CAMERA | GIII_PERM_BLUETOOTH)); /* one dialog */
    CHECK(d.granted == 0);
    CHECK(giii_trust_answer(&t, &game, d.needs_consent, GIII_PERM_BLUETOOTH, true) == GIII_OK);
    d = giii_trust_evaluate(&t, &game, GIII_PERM_CAMERA | GIII_PERM_BLUETOOTH);
    CHECK(d.granted == GIII_PERM_BLUETOOTH && d.denied == GIII_PERM_CAMERA &&
          d.needs_consent == 0); /* remembered: no prompt on the next run */
    /* A later version asking for one more group asks only for that group. */
    d = giii_trust_evaluate(&t, &game, GIII_PERM_CAMERA | GIII_PERM_BLUETOOTH | GIII_PERM_NETWORK);
    CHECK(d.needs_consent == GIII_PERM_NETWORK);
    CHECK(giii_trust_answer(&t, &game, GIII_PERM_NETWORK, GIII_PERM_CAMERA, true) ==
          GIII_ERR_INVALID_ARG); /* cannot grant what was not asked */
    CHECK(giii_trust_evaluate(&t, &game, GIII_PERM_SYSTEM).granted == 0);
}

static void test_identity_is_key_not_id(void)
{
    giii_identity_t official = id(GIII_ORIGIN_OFFICIAL, "ed25519:aa11", "dev.pet");
    giii_identity_t fake = id(GIII_ORIGIN_LOCAL, "local:proj", "dev.pet");
    giii_identity_t update = id(GIII_ORIGIN_SIGNED_USB, "ed25519:aa11", "dev.pet");
    CHECK(giii_identity_compare(&official, &fake) == GIII_TRUST_PUBLISHER_CHANGED);
    CHECK(giii_identity_compare(&official, &update) == GIII_TRUST_SAME);
    CHECK(giii_identity_compare(NULL, &fake) == GIII_TRUST_NEW_PACKAGE);
    giii_trust_init(&t, NULL);
    giii_trust_answer(&t, &official, GIII_PERM_CAMERA, GIII_PERM_CAMERA, true);
    /* Same id from another author inherits nothing. */
    CHECK(giii_trust_evaluate(&t, &fake, GIII_PERM_CAMERA).needs_consent == GIII_PERM_CAMERA);
    CHECK(giii_trust_evaluate(&t, &update, GIII_PERM_CAMERA).granted == GIII_PERM_CAMERA);
}

static void test_developer_mode_projects(void)
{
    giii_trust_init(&t, NULL);
    giii_identity_t proj = id(GIII_ORIGIN_DEV_PROJECT, "local:dodge", "dev.me.dodge");
    uint32_t want = GIII_PERM_EXPERIMENTAL_API | GIII_PERM_NATIVE | GIII_PERM_BLUETOOTH;
    giii_trust_decision_t d = giii_trust_evaluate(&t, &proj, want);
    CHECK(d.denied == (GIII_PERM_EXPERIMENTAL_API | GIII_PERM_NATIVE)); /* needs dev mode */
    CHECK(giii_trust_trust_project(&t, "local:dodge") == GIII_ERR_STATE);
    giii_trust_set_developer_mode(&t, true);
    d = giii_trust_evaluate(&t, &proj, want);
    CHECK(d.needs_consent == want && d.native_warning);
    CHECK(giii_trust_trust_project(&t, "local:dodge") == GIII_OK);
    for (int rebuild = 0; rebuild < 50; rebuild++) { /* hot reload loop: never prompts */
        d = giii_trust_evaluate(&t, &proj, want);
        CHECK(d.granted == want && d.needs_consent == 0);
    }
    /* Another project is not covered, and turning dev mode off withdraws project trust. */
    giii_identity_t other = id(GIII_ORIGIN_DEV_PROJECT, "local:other", "dev.me.dodge");
    CHECK(giii_trust_evaluate(&t, &other, want).needs_consent == want);
    giii_trust_set_developer_mode(&t, false);
    CHECK(giii_trust_evaluate(&t, &proj, want).granted == 0); /* back to asking */
    CHECK(giii_trust_trust_project(&t, "dodge") == GIII_ERR_INVALID_ARG);
}

static void test_forget_and_persistence(void)
{
    giii_memfs_t mem;
    giii_fs_t fs;
    giii_memfs_init(&mem, &fs, 1u << 20);
    giii_saves_t store;
    giii_saves_init(&store, &fs, "/sys/trust", 2);
    giii_trust_init(&t, &store);
    CHECK(giii_trust_load(&t) == GIII_OK);
    giii_identity_t game = id(GIII_ORIGIN_OFFICIAL, "ed25519:bb", "dev.game");
    giii_trust_answer(&t, &game, GIII_PERM_MICROPHONE, GIII_PERM_MICROPHONE, true);
    giii_trust_set_developer_mode(&t, true);
    CHECK(giii_trust_save(&t) == GIII_OK);
    giii_trust_init(&t, &store);
    CHECK(giii_trust_load(&t) == GIII_OK);
    CHECK(t.state.developer_mode);
    CHECK(giii_trust_evaluate(&t, &game, GIII_PERM_MICROPHONE).granted == GIII_PERM_MICROPHONE);
    CHECK(giii_trust_forget(&t, &game) == GIII_OK);
    CHECK(giii_trust_evaluate(&t, &game, GIII_PERM_MICROPHONE).needs_consent ==
          GIII_PERM_MICROPHONE);
    CHECK(!t.state.telemetry); /* off by default */
    giii_memfs_free(&mem);
}

static giii_err_t rt_create(void *c, giii_app_instance_t *i, void **s)
{
    (void)c;
    *s = i;
    return GIII_OK;
}
static giii_err_t rt_deliver(void *c, giii_app_instance_t *i, void *s, const giii_event_t *e)
{
    (void)c;
    (void)i;
    (void)s;
    (void)e;
    return GIII_OK;
}

static void test_supervisor_integration(void)
{
    static giii_platform_fake_t fake;
    static giii_platform_t p;
    static giii_supervisor_t sup;
    static giii_app_instance_t apps[2];
    static const giii_runtime_t rt = {.name = "t", .create = rt_create, .deliver = rt_deliver};
    giii_platform_fake_init(&fake, &p);
    giii_trust_init(&t, NULL);
    giii_supervisor_config_t cfg = {.platform = &p,
                                    .max_apps = 2,
                                    .mem_pool_bytes = 10,
                                    .permissions_for = giii_trust_permissions_for,
                                    .perm_ctx = &t};
    giii_sup_init(&sup, &cfg, apps);
    giii_sup_add_runtime(&sup, &rt);
    giii_app_desc_t d = {.id = "dev.cam",
                         .publisher_key = "ed25519:cc",
                         .origin = GIII_ORIGIN_OFFICIAL,
                         .sdk_min = GIII_SDK_VERSION,
                         .runtime = "t",
                         .permissions = GIII_PERM_CAMERA};
    giii_owner_t a;
    char why[64];
    giii_sup_launch(&sup, &d, true, &a, why, sizeof(why));
    CHECK(!giii_sup_has_perm(&sup, a, GIII_PERM_CAMERA)); /* not asked yet */
    giii_identity_t who;
    giii_trust_identity_of(&d, &who);
    giii_trust_answer(&t, &who, GIII_PERM_CAMERA, GIII_PERM_CAMERA, true);
    giii_sup_grant(&sup, a, GIII_PERM_CAMERA);
    CHECK(giii_sup_has_perm(&sup, a, GIII_PERM_CAMERA));
    giii_sup_stop(&sup, a, GIII_OK);
    giii_sup_tick(&sup);
    giii_sup_launch(&sup, &d, true, &a, why, sizeof(why));
    CHECK(giii_sup_has_perm(&sup, a, GIII_PERM_CAMERA)); /* remembered on relaunch */
}

static void test_privacy_indicators(void)
{
    giii_privacy_set(GIII_INDICATOR_CAMERA, 3, true);
    giii_owner_t o;
    CHECK(giii_privacy_active(GIII_INDICATOR_CAMERA, &o) && o == 3);
    giii_privacy_clear_owner(3);
    CHECK(!giii_privacy_active(GIII_INDICATOR_CAMERA, &o));
}

int main(void)
{
    RUN(test_low_impact_never_prompts_and_consent_is_grouped);
    RUN(test_identity_is_key_not_id);
    RUN(test_developer_mode_projects);
    RUN(test_forget_and_persistence);
    RUN(test_supervisor_integration);
    RUN(test_privacy_indicators);
    TEST_EXIT();
}
