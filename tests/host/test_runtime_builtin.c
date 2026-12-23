#include "giii/platform_fake.h"
#include "giii/runtime/builtin.h"
#include "giii_test.h"

static int ran;
static int app_ok(const giii_app_args_t *args)
{
    ran++;
    return strcmp(args->app_id, "dev.t.ok") == 0 ? 0 : 1;
}

static int app_fail(const giii_app_args_t *args)
{
    (void)args;
    return 3;
}

static const giii_builtin_app_t builtins[] = {{"dev.t.ok", app_ok}, {"dev.t.fail", app_fail}};

static void test_one_shot_apps(void)
{
    giii_platform_fake_t fake;
    giii_platform_t p;
    giii_platform_fake_init(&fake, &p);
    static giii_supervisor_t sup;
    static giii_app_instance_t apps[2];
    giii_supervisor_config_t cfg = {.platform = &p, .max_apps = 2, .mem_pool_bytes = 1000};
    giii_sup_init(&sup, &cfg, apps);
    giii_builtin_runtime_t rt;
    giii_builtin_runtime_init(&rt, &sup, builtins, 2);
    giii_sup_add_runtime(&sup, &rt.runtime);

    giii_app_desc_t ok = {
        .id = "dev.t.ok", .sdk_min = GIII_SDK_VERSION, .runtime = "native-builtin"};
    giii_app_desc_t fail = ok;
    fail.id = "dev.t.fail";
    giii_app_desc_t missing = ok;
    missing.id = "dev.t.missing";
    giii_owner_t a, b, c;
    char why[96];
    CHECK(giii_sup_launch(&sup, &ok, true, &a, why, sizeof(why)) == GIII_OK);
    CHECK(giii_sup_launch(&sup, &fail, false, &b, why, sizeof(why)) == GIII_OK);
    CHECK(giii_sup_launch(&sup, &missing, false, &c, why, sizeof(why)) == GIII_ERR_NOT_FOUND);
    CHECK_CONTAINS(why, "not built into this firmware");
    giii_sup_tick(&sup);
    giii_sup_tick(&sup);
    CHECK(ran == 1);
    CHECK(giii_sup_app(&sup, a)->state == GIII_APP_STOPPED);
    CHECK(giii_sup_app(&sup, a)->exit_reason == GIII_OK);
    CHECK(giii_sup_app(&sup, b)->exit_reason == GIII_ERR_IO);
}

int main(void)
{
    RUN(test_one_shot_apps);
    TEST_EXIT();
}
