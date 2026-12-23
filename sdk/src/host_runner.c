/* PC entry point: runs an SDK app against the fake platform backend. */
#include <stdio.h>

#include "giii/sdk.h"

int main(int argc, char **argv)
{
    giii_app_args_t args = {
        .sdk_version = giii_sdk_runtime_version(),
        .app_id = argc > 1 ? argv[1] : "dev.local.app",
    };
    int rc = giii_app_main(&args);
    if (rc != 0) {
        (void)fprintf(stderr, "app exited with %d\n", rc);
    }
    return rc == 0 ? 0 : 1;
}
