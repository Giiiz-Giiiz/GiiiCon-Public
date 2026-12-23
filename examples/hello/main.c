/* Minimal GiiiCon SDK app. Builds for the host runner and into the firmware. */
#include "giii/sdk.h"

int giii_app_main(const giii_app_args_t *args)
{
    if (args->sdk_version != GIII_SDK_VERSION) {
        giii_log(GIII_LOG_WARN, "built for SDK 0x%06x, running on 0x%06x",
                 (unsigned)GIII_SDK_VERSION, (unsigned)args->sdk_version);
    }
    giii_log(GIII_LOG_INFO, "hello from %s at t=%lld us", args->app_id,
             (long long)giii_time_monotonic_us());
    return 0;
}
