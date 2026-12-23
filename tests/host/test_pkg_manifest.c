#include "giii/pkg/manifest.h"
#include "giii_test.h"

static const char *BASE =
    "{\"manifest_version\":1,\"id\":\"dev.a.b\",\"type\":\"app\",\"name\":{\"en\":\"A\"},"
    "\"version\":\"1.2.3\",\"publisher\":\"me\",\"sdk\":{\"min\":\"0.2.0\"},"
    "\"runtime\":\"wasm\",\"entry\":\"main.wasm\",\"permissions\":[\"camera\",\"bluetooth\"],"
    "\"resources\":{\"memory_min\":1000,\"memory_request\":5000},"
    "\"required_features\":[\"imu.gyro\"],\"background\":true,"
    "\"dependencies\":[{\"id\":\"dev.lib.x\",\"min\":\"1.0.0\",\"below\":\"2.0.0\"}],"
    "\"license\":\"MIT\"}";

static giii_err_t parse(const char *s, giii_manifest_t *m, char *why)
{
    return giii_manifest_parse(s, strlen(s), m, why, 160);
}

static void test_full_manifest(void)
{
    giii_manifest_t m;
    char why[160];
    CHECK(parse(BASE, &m, why) == GIII_OK);
    CHECK(strcmp(m.id, "dev.a.b") == 0 && m.type == GIII_PKG_APP);
    CHECK(m.version.major == 1 && m.version.minor == 2 && m.version.patch == 3);
    CHECK(m.permissions == (GIII_PERM_CAMERA | GIII_PERM_BLUETOOTH));
    CHECK(m.memory_min == 1000 && m.memory_request == 5000 && m.background);
    CHECK(m.required_count == 1 && strcmp(m.required[0], "imu.gyro") == 0);
    CHECK(m.dep_count == 1 && m.deps[0].below.major == 2);
    CHECK(giii_semver_sdk(&m.sdk_min) == 0x000200);
    CHECK(m.icon[0] == '\0' && m.description_en[0] == '\0');
}

static void expect_bad(const char *from, const char *to, const char *reason)
{
    char doc[1024];
    const char *at = strstr(BASE, from);
    CHECK(at != NULL);
    snprintf(doc, sizeof(doc), "%.*s%s%s", (int)(at - BASE), BASE, to, at + strlen(from));
    giii_manifest_t m;
    char why[160] = "";
    giii_err_t err = parse(doc, &m, why);
    if (err == GIII_OK) {
        fprintf(stderr, "accepted: %s\n", doc);
        giii_test_failures++;
    } else if (reason != NULL && strstr(why, reason) == NULL) {
        fprintf(stderr, "reason '%s' not in '%s'\n", reason, why);
        giii_test_failures++;
    }
}

static void test_sdk_feature_revision(void)
{
    const char *from = "\"min\":\"0.2.0\"";
    const char *to = "\"min\":\"0.2.0\",\"exact\":\"0.2.1\",\"features\":[\"mic@1\"]";
    const char *at = strstr(BASE, from);
    char doc[1024], why[160];
    snprintf(doc, sizeof(doc), "%.*s%s%s", (int)(at - BASE), BASE, to, at + strlen(from));
    giii_manifest_t m;
    CHECK(parse(doc, &m, why) == GIII_OK);
    CHECK(m.has_sdk_exact && m.sdk_exact.patch == 1);
    CHECK(m.sdk_feature_count == 1 && strcmp(m.sdk_features[0], "mic@1") == 0);
}

static void test_rejections(void)
{
    expect_bad("\"min\":\"0.2.0\"", "\"min\":\"0.2.0\",\"features\":[\"mic@0\"]", "revision");
    expect_bad("\"min\":\"0.2.0\"", "\"min\":\"0.2.0\",\"features\":[\"mic@1\",\"mic@2\"]",
               "duplicate");
    expect_bad("\"min\":\"0.2.0\"", "\"min\":\"0.2.0\",\"exact\":\"bad\"", "sdk.exact");
    expect_bad("\"type\":\"app\"", "\"type\":\"rootkit\"", "unknown type");
    expect_bad("\"camera\"", "\"root\"", "unknown permission");
    expect_bad("\"1.2.3\"", "\"1.2\"", "not semver");
    expect_bad("\"1.2.3\"", "\"01.2.3\"", "not semver");
    expect_bad("\"dev.a.b\"", "\"Dev.A\"", "invalid id");
    expect_bad("\"dev.a.b\"", "\"dev..b\"", "invalid id");
    expect_bad("\"runtime\":\"wasm\",", "", "need runtime and entry");
    expect_bad("\"type\":\"app\"", "\"type\":\"theme\"", "cannot contain code");
    expect_bad("\"manifest_version\":1", "\"manifest_version\":2", "manifest_version");
    expect_bad("\"min\":\"1.0.0\",\"below\":\"2.0.0\"", "\"min\":\"2.0.0\",\"below\":\"1.0.0\"",
               "empty range");
    expect_bad("\"dev.lib.x\"", "\"dev.a.b\"", "itself");
    expect_bad("\"background\":true", "\"background\":1", "boolean");
    expect_bad("\"memory_min\":1000", "\"memory_min\":-5", "integer");
    expect_bad("\"imu.gyro\"]", "\"imu.gyro\",\"imu.gyro\"]", "duplicates");
    expect_bad("\"license\":\"MIT\"", "\"license\":\"MIT\",\"id\":\"dev.x.y\"", "JSON");
    expect_bad("\"en\":\"A\"", "\"ja\":\"A\"", "missing en");
}

static void test_icon(void)
{
    const char *from = "\"license\":\"MIT\"";
    const char *at = strstr(BASE, from);
    char doc[1024], why[160];
    snprintf(doc, sizeof(doc), "%.*s\"icon\":\"images/icon.bmp\",%s", (int)(at - BASE), BASE, at);
    giii_manifest_t m;
    CHECK(parse(doc, &m, why) == GIII_OK);
    CHECK(strcmp(m.icon, "images/icon.bmp") == 0);
    expect_bad(from, "\"icon\":\"/abs/icon.bmp\",\"license\":\"MIT\"", "icon");
    expect_bad(from, "\"icon\":\"../other/icon.bmp\",\"license\":\"MIT\"", "icon");
    expect_bad(from, "\"icon\":\"images/icon.png\",\"license\":\"MIT\"", "icon");
    expect_bad(from, "\"icon\":\"a b.bmp\",\"license\":\"MIT\"", "icon");
    expect_bad(from, "\"icon\":7,\"license\":\"MIT\"", "icon");
}

static void test_description(void)
{
    const char *from = "\"license\":\"MIT\"";
    const char *at = strstr(BASE, from);
    char doc[1024], why[160];
    snprintf(doc, sizeof(doc), "%.*s\"description\":{\"en\":\"Tilt.\",\"ja\":\"傾ける\"},%s",
             (int)(at - BASE), BASE, at);
    giii_manifest_t m;
    CHECK(parse(doc, &m, why) == GIII_OK);
    CHECK(strcmp(m.description_en, "Tilt.") == 0 && strcmp(m.description_ja, "傾ける") == 0);
    char big[400];
    memset(big, 'x', 241);
    big[241] = '\0';
    char to[480];
    snprintf(to, sizeof(to), "\"description\":{\"en\":\"%s\"},\"license\":\"MIT\"", big);
    expect_bad(from, to, "at most 240 bytes");
    expect_bad(from, "\"description\":{\"ja\":\"x\"},\"license\":\"MIT\"", "missing en");
    expect_bad(from, "\"description\":\"x\",\"license\":\"MIT\"", "object");
}

static void test_semver_order(void)
{
    giii_semver_t a, b;
    giii_semver_parse("1.0.0-rc1", &a);
    giii_semver_parse("1.0.0", &b);
    CHECK(giii_semver_cmp(&a, &b) < 0);
    giii_semver_parse("1.10.0", &a);
    giii_semver_parse("1.9.9", &b);
    CHECK(giii_semver_cmp(&a, &b) > 0);
    CHECK(giii_semver_parse("1.0.0-", &a) != GIII_OK);
    CHECK(giii_semver_parse("1.0.0.0", &a) != GIII_OK);
}

int main(void)
{
    RUN(test_full_manifest);
    RUN(test_sdk_feature_revision);
    RUN(test_rejections);
    RUN(test_icon);
    RUN(test_description);
    RUN(test_semver_order);
    TEST_EXIT();
}
