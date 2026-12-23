/* Boot-suite module (#9): starts, logs, then spins on event 128 so the OS has to stop it. */
#include "giii_wasm.h"

int32_t giii_start(void)
{
    giii_log(1, giii_abi_version() == 1 ? "wasm selftest up" : "wasm selftest: wrong ABI");
    return 0;
}

int32_t giii_event(int32_t type, int32_t a, int32_t b, int32_t handle, int64_t t_us)
{
    (void)a;
    (void)b;
    (void)handle;
    (void)t_us;
    if (type == 128) {
        for (volatile int i = 0;; i++) {
        }
    }
    return 0;
}
