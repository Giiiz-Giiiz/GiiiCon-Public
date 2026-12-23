#include "giii/sdk.h"
#include "giii_test.h"

/* The host build links examples separately; provide the app entry the SDK declares. */
int giii_app_main(const giii_app_args_t *args)
{
    return args->sdk_version == GIII_SDK_VERSION ? 0 : 1;
}

static void test_version_encoding(void)
{
    CHECK(giii_sdk_runtime_version() == GIII_SDK_VERSION);
    CHECK(((GIII_SDK_VERSION >> 8) & 0xff) == GIII_SDK_VERSION_MINOR);
}

static void test_time_is_monotonic(void)
{
    int64_t a = giii_time_monotonic_us();
    int64_t b = giii_time_monotonic_us();
    CHECK(b >= a);
}

static void test_app_entry(void)
{
    giii_app_args_t args = {.sdk_version = giii_sdk_runtime_version(), .app_id = "t"};
    CHECK(giii_app_main(&args) == 0);
    giii_log(GIII_LOG_INFO, "log works: %d", 42);
}

int main(void)
{
    RUN(test_version_encoding);
    RUN(test_time_is_monotonic);
    RUN(test_app_entry);
    TEST_EXIT();
}
