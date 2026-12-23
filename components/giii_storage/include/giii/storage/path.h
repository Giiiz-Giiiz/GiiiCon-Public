/*
 * Logical storage areas and app path sandboxing (#7).
 *
 * Apps never see real paths. They name an area and a relative path; the
 * storage service maps it to /<area>/<package-id>/<relative>. Relative paths
 * are validated: no "..", no absolute paths, no backslashes or control
 * characters, a portable character set, bounded length and depth, and names
 * that FAT treats specially (trailing dot/space, reserved device names) are
 * rejected so two different names cannot alias the same file. Names are
 * case-insensitive (folded to lowercase), as on FAT.
 */
#pragma once

#include <stddef.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_AREA_PACKAGES = 0, /* immutable installed payloads (read-only for apps) */
    GIII_AREA_DATA = 1,     /* private app data and saves */
    GIII_AREA_MEDIA = 2,    /* shared media; apps reach it only via picker/share handles */
    GIII_AREA_STAGING = 3,  /* package manager staging */
    GIII_AREA_BACKUP = 4,
    GIII_AREA_CACHE = 5, /* may be deleted by the OS at any time */
    GIII_AREA_COUNT
} giii_area_t;

#define GIII_PATH_MAX 192
#define GIII_REL_PATH_MAX 96
#define GIII_REL_DEPTH_MAX 6

const char *giii_area_dir(giii_area_t area);
/* Validates a package id used as a directory name (reverse-DNS, lowercase). */
giii_err_t giii_path_check_package_id(const char *id);
/* Validates an app-supplied relative path. */
giii_err_t giii_path_check_relative(const char *rel);
/* Builds /<area>/<package>[/<rel>] after validating both parts. rel may be NULL or "". */
giii_err_t giii_path_build(giii_area_t area, const char *package, const char *rel, char *out,
                           size_t cap);

#ifdef __cplusplus
}
#endif
