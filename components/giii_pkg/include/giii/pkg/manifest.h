/*
 * Package manifest (sdk/schema/package-manifest.schema.json) parsed on the
 * device with the strict JSON parser. Only the fields the OS acts on are
 * extracted; everything is length-checked, and anything that contradicts the
 * schema (unknown type or permission, code in a declarative package, bad
 * semver) is rejected with a reason.
 */
#pragma once

#include "giii/core/supervisor.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_MANIFEST_MAX_FEATURES 16
#define GIII_MANIFEST_MAX_DEPS 8
#define GIII_MANIFEST_MAX_INTENTS 8
#define GIII_MANIFEST_ABOUT_MAX 240 /* description bytes (UTF-8) per language */

typedef enum {
    GIII_PKG_APP = 0,
    GIII_PKG_THEME,
    GIII_PKG_PROFILE,
    GIII_PKG_WIDGET,
    GIII_PKG_ASSET,
    GIII_PKG_EXTENSION,
    GIII_PKG_TYPE_COUNT
} giii_pkg_type_t;

typedef struct {
    uint16_t major, minor, patch;
    bool prerelease;
} giii_semver_t;

typedef struct {
    char id[65];
    char publisher_key[49]; /* empty: any publisher already installed under this id */
    giii_semver_t min;
    giii_semver_t below; /* exclusive upper bound; major == 0xffff when absent */
} giii_dep_t;

typedef struct {
    char id[65];
    uint8_t type; /* giii_pkg_type_t */
    char version_str[32];
    giii_semver_t version;
    char publisher[65];
    char name_en[65];
    giii_semver_t sdk_min;
    giii_semver_t sdk_exact;
    bool has_sdk_exact;
    char sdk_features[GIII_MANIFEST_MAX_FEATURES][32];
    uint8_t sdk_feature_count;
    char runtime[16];
    char entry[97];
    uint32_t permissions; /* giii_perm_t */
    uint32_t memory_min;
    uint32_t memory_request;
    bool background;
    char required[GIII_MANIFEST_MAX_FEATURES][32];
    uint8_t required_count;
    char optional[GIII_MANIFEST_MAX_FEATURES][32];
    uint8_t optional_count;
    giii_dep_t deps[GIII_MANIFEST_MAX_DEPS];
    uint8_t dep_count;
    char intents[GIII_MANIFEST_MAX_INTENTS][32];
    uint8_t intent_count;
    char icon[97]; /* a BMP inside the package for the Home tile; "" = none */
    /* what it is, one or two sentences, for its page; "" = none (ja: falls back to en) */
    char description_en[GIII_MANIFEST_ABOUT_MAX + 1];
    char description_ja[GIII_MANIFEST_ABOUT_MAX + 1];
} giii_manifest_t;

#define GIII_MANIFEST_ICON_MAX 96 /* icon width and height, px */

giii_err_t giii_manifest_parse(const char *json, size_t len, giii_manifest_t *out, char *why,
                               size_t why_len);
giii_err_t giii_semver_parse(const char *s, giii_semver_t *out);
int giii_semver_cmp(const giii_semver_t *a, const giii_semver_t *b);
uint32_t giii_semver_sdk(const giii_semver_t *v); /* GIII_SDK_VERSION encoding */
const char *giii_pkg_type_name(giii_pkg_type_t t);

#ifdef __cplusplus
}
#endif
