#include "giii/buildinfo.h"

#include "giii_build_config.h"

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#if defined(CONFIG_GIII_PROFILE_RELEASE) && GIII_BUILD_GIT_DIRTY
#warning "release profile built from a dirty working tree"
#endif
#endif

const giii_build_info_t *giii_build_info(void)
{
    static const giii_build_info_t info = {
        .build_id = GIII_BUILD_ID,
        .git_sha = GIII_BUILD_GIT_SHA,
        .git_dirty = GIII_BUILD_GIT_DIRTY != 0,
        .profile = GIII_BUILD_PROFILE,
        .board = GIII_BUILD_BOARD,
        .idf_version = GIII_BUILD_IDF_VERSION,
        .toolchain_lock_sha256 = GIII_BUILD_TOOLCHAIN_LOCK_SHA256,
        .commit_epoch = GIII_BUILD_COMMIT_EPOCH,
        .os_version = GIII_BUILD_OS_VERSION,
        .security_version = GIII_BUILD_OS_SECURITY_VERSION,
        .settings_schema = GIII_BUILD_OS_SETTINGS_SCHEMA,
    };
    return &info;
}
