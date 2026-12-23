#include "giii/storage/path.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

static const char *const AREAS[GIII_AREA_COUNT] = {"/packages", "/data",   "/media",
                                                   "/staging",  "/backup", "/cache"};

const char *giii_area_dir(giii_area_t area)
{
    return (unsigned)area < GIII_AREA_COUNT ? AREAS[area] : NULL;
}

giii_err_t giii_path_check_package_id(const char *id)
{
    if (id == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    size_t n = strlen(id);
    if (n < 3 || n > 64 || id[0] == '.' || id[n - 1] == '.') {
        return GIII_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
        if (!ok || (c == '.' && id[i + 1] == '.')) {
            return GIII_ERR_INVALID_ARG;
        }
    }
    return GIII_OK;
}

static bool reserved_dos_name(const char *seg, size_t len)
{
    static const char *const names[] = {"con",  "prn",  "aux",  "nul",  "com1", "com2",
                                        "com3", "com4", "lpt1", "lpt2", "lpt3"};
    size_t base = 0;
    while (base < len && seg[base] != '.') {
        base++;
    }
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strlen(names[i]) == base && strncasecmp(seg, names[i], base) == 0) {
            return true;
        }
    }
    return false;
}

giii_err_t giii_path_check_relative(const char *rel)
{
    if (rel == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    size_t n = strlen(rel);
    if (n == 0 || n > GIII_REL_PATH_MAX || rel[0] == '/') {
        return GIII_ERR_INVALID_ARG;
    }
    int depth = 0;
    const char *seg = rel;
    for (size_t i = 0; i <= n; i++) {
        char c = rel[i];
        if (c == '/' || c == '\0') {
            size_t len = (size_t)(&rel[i] - seg);
            if (len == 0) {
                return GIII_ERR_INVALID_ARG; /* "a//b" or trailing slash */
            }
            if ((len == 1 && seg[0] == '.') || (len == 2 && seg[0] == '.' && seg[1] == '.')) {
                return GIII_ERR_INVALID_ARG;
            }
            if (seg[len - 1] == '.' || seg[len - 1] == ' ' || seg[0] == ' ') {
                return GIII_ERR_INVALID_ARG; /* FAT strips these: aliasing */
            }
            if (reserved_dos_name(seg, len)) {
                return GIII_ERR_INVALID_ARG;
            }
            if (++depth > GIII_REL_DEPTH_MAX) {
                return GIII_ERR_INVALID_ARG;
            }
            seg = &rel[i + 1];
            continue;
        }
        bool ok = isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == ' ';
        if (!ok) {
            return GIII_ERR_INVALID_ARG; /* backslash, ':', control chars, non-ASCII */
        }
    }
    return GIII_OK;
}

giii_err_t giii_path_build(giii_area_t area, const char *package, const char *rel, char *out,
                           size_t cap)
{
    const char *dir = giii_area_dir(area);
    if (dir == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    giii_err_t err = giii_path_check_package_id(package);
    if (err != GIII_OK) {
        return err;
    }
    int n;
    if (rel == NULL || rel[0] == '\0') {
        n = snprintf(out, cap, "%s/%s", dir, package);
    } else {
        err = giii_path_check_relative(rel);
        if (err != GIII_OK) {
            return err;
        }
        n = snprintf(out, cap, "%s/%s/%s", dir, package, rel);
    }
    if (n < 0 || (size_t)n >= cap) {
        return GIII_ERR_OVERFLOW;
    }
    /* FAT is case-insensitive: fold to lowercase so "Save" and "save" are one name. */
    for (char *p = out; *p != '\0'; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    return GIII_OK;
}
