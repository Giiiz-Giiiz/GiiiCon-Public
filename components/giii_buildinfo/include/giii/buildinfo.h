/*
 * Identity of the running firmware: commit, profile, board and pinned
 * toolchain. Printed at boot and embedded in measurement output so every log
 * and artifact can be traced back to its exact inputs.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *build_id;
    const char *git_sha;
    bool git_dirty;
    const char *profile; /* development / hardware-test / release / host */
    const char *board;
    const char *idf_version;
    const char *toolchain_lock_sha256;
    int64_t commit_epoch;   /* commit time (s), 0 if unknown: the firmware is not older than this */
    const char *os_version; /* firmware/os-version.json (#28) */
    uint32_t security_version; /* images below the highest one run are refused */
    uint32_t settings_schema;  /* format of the OS settings this build writes */
} giii_build_info_t;

const giii_build_info_t *giii_build_info(void);

#ifdef __cplusplus
}
#endif
