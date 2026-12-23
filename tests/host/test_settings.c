/*
 * Settings and profiles (#24): layers and merge rules, what a profile may not do, plans,
 * trials, undo, power cuts during a change, the export allow-list, app settings and the
 * sample profiles.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/settings.h"
#include "giii/settings_shell.h"
#include "giii/storage/memfs.h"
#include "giii_test.h"

#ifndef GIII_EXAMPLES
#define GIII_EXAMPLES "examples"
#endif

static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        *len = 0;
        return NULL;
    }
    (void)fseek(f, 0, SEEK_END);
    long n = ftell(f);
    (void)fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    *len = b != NULL ? fread(b, 1, (size_t)n, f) : 0;
    (void)fclose(f);
    if (b != NULL) {
        b[*len] = '\0';
    }
    return b;
}

/* --- the device around it ----------------------------------------------------------------------
 */

static struct {
    bool no_display;
    char installed[8][65];
    int ninstalled;
} dev;

static bool has_feature(void *ctx, const char *f)
{
    (void)ctx;
    return !(dev.no_display && strcmp(f, "display") == 0);
}

static bool has_package(void *ctx, const char *id, const char *type)
{
    (void)ctx;
    (void)type;
    for (int i = 0; i < dev.ninstalled; i++) {
        if (strcmp(dev.installed[i], id) == 0) {
            return true;
        }
    }
    return false;
}

static const giii_set_env_t env = {has_feature, has_package, NULL};

/* profiles by id, for loads after a restart */
static struct {
    char id[8][65];
    const char *json[8];
    int n;
} lib;

static giii_err_t loader(void *ctx, const char *id, char **json, size_t *len)
{
    (void)ctx;
    for (int i = 0; i < lib.n; i++) {
        if (strcmp(lib.id[i], id) == 0) {
            *len = strlen(lib.json[i]);
            *json = malloc(*len + 1);
            memcpy(*json, lib.json[i], *len + 1);
            return GIII_OK;
        }
    }
    return GIII_ERR_NOT_FOUND;
}

static void lib_add(const char *id, const char *json)
{
    (void)snprintf(lib.id[lib.n], sizeof(lib.id[0]), "%s", id);
    lib.json[lib.n++] = json;
}

static giii_settings_t *S; /* large: heap */
static giii_memfs_t mem;
static giii_fs_t fs;
static giii_saves_t saves;

static void boot(bool wipe)
{
    if (wipe) {
        giii_memfs_free(&mem);
        giii_memfs_init(&mem, &fs, 4u << 20);
        memset(&lib, 0, sizeof(lib));
    }
    CHECK(giii_saves_init(&saves, &fs, "/data/dev.giiicon.os/.saves", 3) == GIII_OK);
    giii_settings_init(S, &env, &saves);
    giii_settings_register_os(S);
}

static giii_set_profile_t P, Q;

static giii_err_t parse(giii_set_profile_t *p, const char *id, const char *json, char *why)
{
    return giii_settings_parse_profile(S, id, json, strlen(json), p, why, 200);
}

static int32_t I(const char *key)
{
    return giii_settings_int(S, key);
}

static const char *str(const char *key)
{
    static giii_set_val_t v;
    CHECK(giii_settings_get(S, key, &v, NULL) == GIII_OK);
    return v.s;
}

static uint8_t origin(const char *key)
{
    giii_set_val_t v;
    uint8_t l = 99;
    CHECK(giii_settings_get(S, key, &v, &l) == GIII_OK);
    return l;
}

/* --- tests ---------------------------------------------------------------------------------------
 */

static void test_layers_and_merge(void)
{
    boot(true);
    char why[200];
    CHECK(I("display.brightness") == 70 && origin("display.brightness") == GIII_SL_DEFAULT);
    const char *a = "{\"schema\":1,\"settings\":{\"display.brightness\":30,"
                    "\"home.favorites\":[\"dev.a.one\",\"dev.a.two\"]}}";
    const char *b = "{\"schema\":1,\"settings\":{\"display.brightness\":50,"
                    "\"home.favorites\":{\"add\":[\"dev.b.three\"]}}}";
    dev.ninstalled = 3;
    (void)snprintf(dev.installed[0], 65, "dev.a.one");
    (void)snprintf(dev.installed[1], 65, "dev.a.two");
    (void)snprintf(dev.installed[2], 65, "dev.b.three");
    CHECK(parse(&P, "dev.p.a", a, why) == GIII_OK && P.n == 2);
    CHECK(parse(&Q, "dev.p.b", b, why) == GIII_OK && Q.n == 2);
    bool trial = true;
    CHECK(giii_settings_enable(S, &P, 0, &trial) == GIII_OK && !trial);
    CHECK(I("display.brightness") == 30 && origin("display.brightness") == GIII_SL_PROFILE);
    CHECK(giii_settings_enable(S, &Q, 0, &trial) == GIII_OK);
    CHECK(I("display.brightness") == 50); /* enabled later: wins */
    CHECK(strcmp(str("home.favorites"), "dev.a.one,dev.a.two,dev.b.three") == 0);
    /* the owner's own value wins over every profile */
    giii_set_val_t v = {.i = 80};
    CHECK(giii_settings_set_user(S, "display.brightness", &v, why, sizeof(why)) == GIII_OK);
    CHECK(I("display.brightness") == 80 && origin("display.brightness") == GIII_SL_USER);
    v.i = 90;
    CHECK(giii_settings_set_session(S, "display.brightness", &v) == GIII_OK);
    CHECK(I("display.brightness") == 90 && origin("display.brightness") == GIII_SL_SESSION);
    S->nsession = 0;
    CHECK(giii_settings_clear_user(S, "display.brightness") == GIII_OK);
    CHECK(I("display.brightness") == 50);
    /* a list removes */
    const char *c = "{\"schema\":1,\"settings\":{\"home.favorites\":{\"remove\":[\"dev.a.one\"]}}}";
    CHECK(parse(&P, "dev.p.c", c, why) == GIII_OK);
    CHECK(giii_settings_enable(S, &P, 0, &trial) == GIII_OK);
    CHECK(strcmp(str("home.favorites"), "dev.a.two,dev.b.three") == 0);
    CHECK(giii_settings_disable(S, "dev.p.b") == GIII_OK);
    CHECK(I("display.brightness") == 30 && strcmp(str("home.favorites"), "dev.a.two") == 0);
    /* out of range by the owner too */
    v.i = 500;
    CHECK(giii_settings_set_user(S, "display.brightness", &v, why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG);
    CHECK_CONTAINS(why, "5..100");
}

static void test_what_a_profile_cannot_do(void)
{
    boot(true);
    char why[200];
    size_t n;
    char *secret = slurp(GIII_FIXTURES "/settings/secret-profile.json", &n);
    char *prot = slurp(GIII_FIXTURES "/settings/protected-profile.json", &n);
    CHECK(secret != NULL && prot != NULL);
    CHECK(parse(&P, "dev.bad.secret", secret, why) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "net.wifi_password is secret");
    CHECK(parse(&P, "dev.bad.perm", prot, why) == GIII_ERR_DENIED);
    CHECK_CONTAINS(why, "cannot change permissions");
    free(secret);
    free(prot);
    static const char *const bad[] = {"trust.root", "security.debug", "efuse.burn",
                                      "charge.current_ma", "system.home_button"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        char json[160];
        (void)snprintf(json, sizeof(json), "{\"schema\":1,\"settings\":{\"%s\":1}}", bad[i]);
        CHECK(parse(&P, "dev.bad.x", json, why) == GIII_ERR_DENIED);
    }
    CHECK(parse(&P, "dev.bad.x", "{\"schema\":1,\"settings\":{},\"script\":\"x\"}", why) ==
          GIII_ERR_INVALID_ARG);
    CHECK(parse(&P, "dev.bad.x", "{\"schema\":9,\"settings\":{}}", why) == GIII_ERR_INCOMPATIBLE);
    CHECK(parse(&P, "dev.bad.x", "[1]", why) == GIII_ERR_CORRUPT);
}

static void test_what_is_skipped(void)
{
    boot(true);
    char why[200];
    dev.no_display = true;
    dev.ninstalled = 0;
    /* a setting whose meaning changed: schema 2 doubles the value of schema 1 */
    giii_set_desc_t d = {.type = GIII_SET_INT,
                         .flags = GIII_SETF_EXPORTABLE,
                         .schema = 2,
                         .def = 10,
                         .min = 0,
                         .max = 100};
    (void)snprintf(d.key, sizeof(d.key), "test.scaled");
    d.migrate = NULL;
    CHECK(giii_settings_register(S, &d) == GIII_OK);
    CHECK(giii_settings_register(S, &d) == GIII_ERR_EXISTS);
    const char *j = "{\"schema\":1,\"schemas\":{\"sound.volume\":7,\"test.scaled\":1},"
                    "\"settings\":{"
                    "\"display.brightness\":40,"                   /* no display: not applied */
                    "\"sound.volume\":20,"                         /* written for a newer schema */
                    "\"test.scaled\":30,"                          /* older schema, migrated */
                    "\"power.dim_after_s\":99999,"                 /* out of range */
                    "\"net.airplane\":\"yes\","                    /* wrong type */
                    "\"shell.theme\":\"dev.giiicon.themes.gone\"," /* not installed */
                    "\"home.widgets\":[\"dev.example.clock\"],"    /* a widget that is not there */
                    "\"device.name\":\"Alice's\","                 /* this unit only */
                    "\"future.thing\":1,"                          /* this OS does not know it */
                    "\"display.reduced_motion\":true}}";
    CHECK(parse(&P, "dev.p.mixed", j, why) == GIII_OK);
    CHECK(P.n == 2); /* only test.scaled and reduced_motion are applied */
    giii_plan_t plan;
    giii_settings_plan(S, &P, &plan);
    int seen[16] = {0};
    for (uint8_t i = 0; i < plan.n; i++) {
        seen[plan.rows[i].status]++;
        if (strcmp(plan.rows[i].key, "test.scaled") == 0) {
            CHECK(plan.rows[i].migrated && strcmp(plan.rows[i].to, "30") == 0);
        }
    }
    CHECK(seen[GIII_PLAN_NO_FEATURE] == 1 && seen[GIII_PLAN_NEWER] == 1);
    CHECK(seen[GIII_PLAN_INVALID] == 2 && seen[GIII_PLAN_MISSING_PKG] == 2);
    CHECK(seen[GIII_PLAN_NOT_PORTABLE] == 1 && seen[GIII_PLAN_UNKNOWN] == 1);
    CHECK(seen[GIII_PLAN_CHANGE] == 2 && plan.changes == 2 && !plan.needs_trial);
    dev.no_display = false;
}

static int32_t halve(uint16_t from, int32_t v)
{
    return from < 2 ? v * 2 : v;
}

static void test_migration(void)
{
    boot(true);
    char why[200];
    giii_set_desc_t d = {.type = GIII_SET_INT,
                         .flags = GIII_SETF_EXPORTABLE,
                         .schema = 2,
                         .def = 10,
                         .min = 0,
                         .max = 100,
                         .migrate = halve};
    (void)snprintf(d.key, sizeof(d.key), "test.scaled");
    CHECK(giii_settings_register(S, &d) == GIII_OK);
    CHECK(parse(&P, "dev.p.m",
                "{\"schema\":1,\"schemas\":{\"test.scaled\":1},"
                "\"settings\":{\"test.scaled\":30}}",
                why) == GIII_OK);
    CHECK(P.n == 1 && P.items[0].v.i == 60 && P.migrated[0]);
    CHECK(parse(&P, "dev.p.m", "{\"schema\":1,\"settings\":{\"test.scaled\":30}}", why) == GIII_OK);
    CHECK(P.items[0].v.i == 30 && !P.migrated[0]); /* no schema stated: today's meaning */
}

static void test_plan_trial_and_undo(void)
{
    boot(true);
    char why[200];
    giii_set_val_t v = {.i = 1};
    CHECK(giii_settings_set_user(S, "sound.volume", &v, why, sizeof(why)) == GIII_OK);
    const char *j = "{\"schema\":1,\"settings\":{\"input.left_handed\":true,"
                    "\"sound.volume\":50,\"display.brightness\":70}}";
    CHECK(parse(&P, "dev.p.left", j, why) == GIII_OK);
    giii_plan_t plan;
    giii_settings_plan(S, &P, &plan);
    CHECK(plan.needs_trial && plan.changes == 1);
    for (uint8_t i = 0; i < plan.n; i++) {
        const giii_plan_row_t *r = &plan.rows[i];
        if (strcmp(r->key, "sound.volume") == 0) {
            CHECK(r->status == GIII_PLAN_OVERRIDDEN && strcmp(r->to, "50") == 0);
        } else if (strcmp(r->key, "display.brightness") == 0) {
            CHECK(r->status == GIII_PLAN_SAME);
        } else {
            CHECK(r->status == GIII_PLAN_CHANGE && r->preview && strcmp(r->from, "false") == 0);
        }
    }
    /* not confirmed: back by itself */
    bool trial = false;
    CHECK(giii_settings_enable(S, &P, 1000, &trial) == GIII_OK && trial);
    CHECK(I("input.left_handed") == 1);
    CHECK(!giii_settings_tick(S, 1000 + GIII_SET_TRY_US - 1));
    CHECK(giii_settings_tick(S, 1000 + GIII_SET_TRY_US));
    CHECK(I("input.left_handed") == 0 && S->st.nactive == 0);
    /* confirmed: stays; undo goes back, undo again comes forward */
    CHECK(giii_settings_enable(S, &P, 2000, &trial) == GIII_OK && trial);
    CHECK(giii_settings_confirm(S) == GIII_OK);
    CHECK(!giii_settings_tick(S, 2000 + GIII_SET_TRY_US * 2) && I("input.left_handed") == 1);
    CHECK(giii_settings_undo(S) == GIII_OK && I("input.left_handed") == 0);
    lib_add("dev.p.left", j);
    S->loader = loader;
    CHECK(giii_settings_undo(S) == GIII_OK && I("input.left_handed") == 1);
    /* a dim screen needs a trial too */
    CHECK(parse(&Q, "dev.p.dim", "{\"schema\":1,\"settings\":{\"display.brightness\":10}}", why) ==
          GIII_OK);
    giii_settings_plan(S, &Q, &plan);
    CHECK(plan.needs_trial);
    /* the owner's own value is never touched by a profile, and stays after undo */
    CHECK(I("sound.volume") == 1);
}

/* Lose power at every operation of enabling a profile, with and without a trial. */
static void test_power_cut_during_change(void)
{
    char why[200];
    const char *calm = "{\"schema\":1,\"settings\":{\"sound.volume\":10}}";
    const char *risky = "{\"schema\":1,\"settings\":{\"input.controller_only\":true}}";
    for (int r = 0; r < 2; r++) {
        const char *j = r ? risky : calm;
        const char *id = r ? "dev.p.risky" : "dev.p.calm";
        boot(true);
        lib_add(id, j);
        CHECK(giii_settings_load(S, loader, NULL, NULL) == GIII_OK);
        CHECK(parse(&P, id, j, why) == GIII_OK);
        long base = mem.ops;
        CHECK(giii_settings_enable(S, &P, 0, NULL) == GIII_OK);
        long total = mem.ops - base;
        int saw_old = 0, saw_new = 0;
        for (long cut = 0; cut <= total; cut++) {
            boot(true);
            lib_add(id, j);
            CHECK(giii_settings_load(S, loader, NULL, NULL) == GIII_OK);
            CHECK(parse(&P, id, j, why) == GIII_OK);
            mem.fail_after_ops = mem.ops + cut;
            (void)giii_settings_enable(S, &P, 0, NULL);
            giii_memfs_power_cycle(&mem);
            mem.fail_after_ops = -1;
            boot(false);
            bool reverted = false;
            CHECK(giii_settings_load(S, loader, NULL, &reverted) == GIII_OK);
            bool is_new = S->st.nactive == 1;
            saw_new += is_new;
            saw_old += !is_new;
            if (r == 1) {
                CHECK(!is_new); /* a trial never survives a restart */
                CHECK(I("input.controller_only") == 0);
            } else {
                CHECK(I("sound.volume") == (is_new ? 10 : 60));
            }
        }
        CHECK(saw_old > 0 && (r == 1 || saw_new > 0));
    }
}

static const char *const GOLDEN = GIII_FIXTURES "/settings/export-golden.json";

static void test_export_allow_list(void)
{
    boot(true);
    char why[200];
    static const struct {
        const char *key;
        const char *text;
    } set[] = {{"display.brightness", "40"},
               {"display.large_text", "true"},
               {"sound.volume", "25"},
               {"shell.language", "en"},
               {"time.timezone", "Europe/Paris"},
               {"net.wifi_ssid", "HomeNet-1234"},
               {"net.wifi_password", "correct horse battery staple"},
               {"net.ble_bonds", "aa:bb:cc:dd:ee:ff=LTK0123456789"},
               {"account.token", "tok_live_ABCDEF"},
               {"device.id", "giii-0001-serial"},
               {"device.name", "Alice's GiiiCon"},
               {"sensor.imu_calibration", "gx=1.2,gy=-0.4"},
               {"time.wall_offset", "12345"}};
    for (size_t i = 0; i < sizeof(set) / sizeof(set[0]); i++) {
        int k = giii_settings_find(S, set[i].key);
        if (k < 0) {
            fprintf(stderr, "  no setting %s\n", set[i].key);
            CHECK(false);
            continue;
        }
        giii_set_val_t v;
        CHECK(giii_settings_parse_value(&S->desc[k], set[i].text, &v, why, sizeof(why)) == GIII_OK);
        CHECK(giii_settings_set_user(S, set[i].key, &v, why, sizeof(why)) == GIII_OK);
    }
    static char out[4096];
    size_t n = giii_settings_export(S, out, sizeof(out));
    CHECK(n > 0);
    static const char *const never[] = {"wifi",  "HomeNet", "horse",   "ble_",   "LTK",
                                        "token", "tok_",    "device.", "serial", "Alice",
                                        "imu",   "gx=",     "offset",  "12345"};
    for (size_t i = 0; i < sizeof(never) / sizeof(never[0]); i++) {
        if (strstr(out, never[i]) != NULL) {
            fprintf(stderr, "  export leaked \"%s\"\n", never[i]);
            CHECK(false);
        }
    }
#ifdef GIII_WRITE_GOLDEN
    FILE *f = fopen(GOLDEN, "wb");
    (void)fwrite(out, 1, n, f);
    (void)fclose(f);
#endif
    size_t gl = 0;
    char *golden = slurp(GOLDEN, &gl);
    CHECK(golden != NULL && gl == n && memcmp(golden, out, n) == 0);
    free(golden);

    /* device B: the export is a profile; it applies and reproduces the portable part */
    static char copy[4096];
    memcpy(copy, out, n + 1);
    boot(true);
    CHECK(parse(&P, "dev.export.from_a", copy, why) == GIII_OK);
    CHECK(P.nskipped == 0 && P.n == 5);
    CHECK(giii_settings_enable(S, &P, 0, NULL) == GIII_OK);
    CHECK(I("display.brightness") == 40 && I("sound.volume") == 25 && I("display.large_text"));
    CHECK(strcmp(str("time.timezone"), "Europe/Paris") == 0 && I("shell.language") == 1);
    CHECK(str("net.wifi_ssid")[0] == '\0');
}

static void test_app_settings(void)
{
    boot(true);
    char why[200];
    const char *pet = "{\"schema\":1,\"settings\":["
                      "{\"key\":\"sleep_hours\",\"type\":\"int\",\"default\":8,\"min\":1,"
                      "\"max\":12,\"exportable\":true,\"label\":{\"ja\":\"睡眠時間\",\"en\":"
                      "\"Sleep hours\"}},"
                      "{\"key\":\"mood\",\"type\":\"enum\",\"values\":[\"calm\",\"lively\"],"
                      "\"default\":\"lively\",\"exportable\":true},"
                      "{\"key\":\"cloud_token\",\"type\":\"string\",\"secret\":true,"
                      "\"exportable\":true}]}";
    CHECK(giii_settings_register_app(S, "dev.giiicon.pet", pet, strlen(pet), why, sizeof(why)) ==
          GIII_OK);
    CHECK(I("app.dev.giiicon.pet.sleep_hours") == 8 && I("app.dev.giiicon.pet.mood") == 1);
    CHECK(parse(&P, "dev.p.pet",
                "{\"schema\":1,\"settings\":{\"app.dev.giiicon.pet.sleep_hours\":"
                "10,\"app.dev.giiicon.pet.mood\":\"calm\"}}",
                why) == GIII_OK);
    CHECK(giii_settings_enable(S, &P, 0, NULL) == GIII_OK);
    CHECK(I("app.dev.giiicon.pet.sleep_hours") == 10 && I("app.dev.giiicon.pet.mood") == 0);
    giii_set_val_t v;
    (void)snprintf(v.s, sizeof(v.s), "secret-123");
    CHECK(giii_settings_set_user(S, "app.dev.giiicon.pet.cloud_token", &v, why, sizeof(why)) ==
          GIII_OK);
    static char out[4096];
    CHECK(giii_settings_export(S, out, sizeof(out)) > 0);
    CHECK_CONTAINS(out, "\"app.dev.giiicon.pet.sleep_hours\": 10");
    CHECK(strstr(out, "secret-123") == NULL && strstr(out, "cloud_token") == NULL);
    CHECK(parse(&Q, "dev.p.bad",
                "{\"schema\":1,\"settings\":{\"app.dev.giiicon.pet.cloud_token\":"
                "\"x\"}}",
                why) == GIII_ERR_DENIED);
    const char *bad = "{\"schema\":1,\"settings\":[{\"key\":\"Bad Key\",\"type\":\"int\"}]}";
    CHECK(giii_settings_register_app(S, "dev.x", bad, strlen(bad), why, sizeof(why)) ==
          GIII_ERR_INVALID_ARG);
}

static void test_legacy_profile(void)
{
    boot(true);
    char why[200];
    CHECK(parse(&P, "dev.giiicon.samples.night", "{\"brightness\":40,\"glow\":1}", why) == GIII_OK);
    CHECK(P.n == 1 && strcmp(P.items[0].key, "display.brightness") == 0 && P.items[0].v.i == 40);
    CHECK(P.nskipped == 1);
}

/* The samples in examples/profiles: they parse fully, conflict as the rules say and undo. */
static void test_sample_profiles(void)
{
    boot(true);
    dev.ninstalled = 1;
    (void)snprintf(dev.installed[0], 65, "dev.giiicon.themes.retro");
    static const char *const names[] = {"night", "pet", "left-handed", "accessibility"};
    static char *json[4];
    static giii_set_profile_t prof[4];
    char why[200];
    for (int i = 0; i < 4; i++) {
        char path[256];
        size_t n;
        (void)snprintf(path, sizeof(path), "%s/profiles/%s/profile.json", GIII_EXAMPLES, names[i]);
        json[i] = slurp(path, &n);
        CHECK(json[i] != NULL);
        char id[65];
        (void)snprintf(id, sizeof(id), "dev.giiicon.profiles.%s", names[i]);
        CHECK(giii_settings_parse_profile(S, id, json[i], n, &prof[i], why, sizeof(why)) ==
              GIII_OK);
        CHECK(prof[i].nskipped == 0);
        lib_add(id, json[i]);
    }
    S->loader = loader;
    giii_plan_t plan;
    giii_settings_plan(S, &prof[0], &plan);
    CHECK(plan.needs_trial); /* night: dim + a theme */
    CHECK(giii_settings_enable(S, &prof[0], 0, NULL) == GIII_OK &&
          giii_settings_confirm(S) == GIII_OK);
    CHECK(I("display.brightness") == 25 &&
          strcmp(str("shell.theme"), "dev.giiicon.themes.retro") == 0);
    CHECK(giii_settings_enable(S, &prof[3], 0, NULL) == GIII_OK);
    CHECK(I("display.brightness") == 90 && I("sound.volume") == 80); /* the later one wins */
    CHECK(I("display.reduced_motion") == 1);
    CHECK(giii_settings_enable(S, &prof[1], 0, NULL) == GIII_OK);
    CHECK(I("sound.volume") == 30 && I("power.saver") == 1 && I("display.brightness") == 90);
    CHECK(giii_settings_undo(S) == GIII_OK); /* pet off again */
    CHECK(I("sound.volume") == 80 && I("power.saver") == 0);
    CHECK(giii_settings_disable(S, "dev.giiicon.profiles.accessibility") == GIII_OK);
    CHECK(I("display.brightness") == 25 && I("sound.volume") == 15);
    bool trial = false;
    CHECK(giii_settings_enable(S, &prof[2], 0, &trial) == GIII_OK && trial); /* left-handed */
    /* the theme the night profile names was removed meanwhile: it drops at the next load */
    giii_settings_confirm(S);
    for (int i = 0; i < 4; i++) {
        free(json[i]);
    }
}

static void test_restart_reads_profiles_back(void)
{
    boot(true);
    char why[200];
    const char *j = "{\"schema\":1,\"settings\":{\"sound.volume\":5}}";
    lib_add("dev.p.quiet", j);
    CHECK(giii_settings_load(S, loader, NULL, NULL) == GIII_OK);
    CHECK(parse(&P, "dev.p.quiet", j, why) == GIII_OK);
    CHECK(giii_settings_enable(S, &P, 0, NULL) == GIII_OK);
    boot(false);
    CHECK(giii_settings_load(S, loader, NULL, NULL) == GIII_OK);
    CHECK(I("sound.volume") == 5);
    /* the package went away: the profile drops, its settings with it, and the owner hears */
    lib.n = 0;
    boot(false);
    CHECK(giii_settings_load(S, loader, NULL, NULL) == GIII_OK);
    CHECK(S->st.nactive == 0 && I("sound.volume") == 60 && strcmp(S->dropped, "dev.p.quiet") == 0);
}

/* --- the shell over the real settings (what firmware/main/shell_glue.c does) ------------------ */

static giii_shell_t *sh;
static uint16_t px[320 * 240];
static giii_canvas_t screen;
static int64_t now = 1000000;
static uint8_t prefs_blob[4096];
static size_t prefs_len;
static uint32_t pushed_gen;

static const char *night = "{\"schema\":1,\"settings\":{\"display.brightness\":25,"
                           "\"sound.volume\":15,\"display.reduced_motion\":true}}";
static const char *lefty = "{\"schema\":1,\"settings\":{\"input.left_handed\":true}}";

static giii_err_t parse_by_id(const char *id, giii_set_profile_t *p)
{
    char *json = NULL;
    size_t len = 0;
    char why[200];
    giii_err_t e = loader(NULL, id, &json, &len);
    if (e == GIII_OK) {
        e = giii_settings_parse_profile(S, id, json, len, p, why, sizeof(why));
    }
    free(json);
    return e;
}

static void push(void)
{
    if (sh != NULL && S->generation != pushed_gen) {
        pushed_gen = S->generation;
        giii_shell_prefs_t p;
        giii_sset_prefs(S, giii_shell_prefs(sh), &p);
        giii_shell_set_prefs(sh, &p);
    }
}

static bool inst_fn(void *c, uint32_t i, giii_sh_pkg_t *o)
{
    (void)c;
    static const char *const ids[] = {"dev.giiicon.profiles.night", "dev.giiicon.profiles.left"};
    static const char *const names[] = {"Night", "Left-handed"};
    if (i >= 2) {
        return false;
    }
    memset(o, 0, sizeof(*o));
    (void)snprintf(o->id, sizeof(o->id), "%s", ids[i]);
    (void)snprintf(o->name, sizeof(o->name), "%s", names[i]);
    (void)snprintf(o->version, sizeof(o->version), "1.0.0");
    o->type = GIII_SH_PROFILE;
    o->installed = true;
    return true;
}

static int plan_fn(void *c, const char *id, giii_sh_plan_row_t *rows, uint8_t max, uint8_t *n,
                   bool *trial)
{
    (void)c;
    giii_err_t e = parse_by_id(id, &P);
    if (e != GIII_OK) {
        return e;
    }
    giii_plan_t plan;
    giii_settings_plan(S, &P, &plan);
    giii_sset_plan_rows(S, &plan, giii_shell_prefs(sh)->lang, rows, max, n);
    *trial = plan.needs_trial;
    return 0;
}

static int enable_fn(void *c, const char *id, bool *trial)
{
    (void)c;
    giii_err_t e = parse_by_id(id, &P);
    if (e == GIII_OK) {
        e = giii_settings_enable(S, &P, now, trial);
    }
    push();
    return e;
}

static int end_trial_fn(void *c, bool keep)
{
    (void)c;
    giii_err_t e = keep ? giii_settings_confirm(S) : giii_settings_undo(S);
    push();
    return e;
}

static bool active_fn(void *c, uint32_t i, char id[65])
{
    (void)c;
    if (i >= S->st.nactive) {
        return false;
    }
    (void)snprintf(id, 65, "%s", S->st.active[i]);
    return true;
}

static int disable_fn(void *c, const char *id)
{
    (void)c;
    giii_err_t e = giii_settings_disable(S, id);
    push();
    return e;
}

static int undo_fn(void *c)
{
    (void)c;
    giii_err_t e = giii_settings_undo(S);
    push();
    return e;
}

static void changed_fn(void *c, const char *key, const char *value)
{
    (void)c;
    CHECK(giii_sset_changed(S, key, value) == GIII_OK);
}

static bool load_fn(void *c, const char *key, void *buf, size_t len)
{
    (void)c;
    (void)key;
    if (len != prefs_len) {
        return false;
    }
    memcpy(buf, prefs_blob, len);
    return true;
}

static void save_fn(void *c, const char *key, const void *buf, size_t len)
{
    (void)c;
    (void)key;
    memcpy(prefs_blob, buf, len);
    prefs_len = len;
}

static const giii_shell_ops_t shops = {.installed = inst_fn,
                                       .profile_plan = plan_fn,
                                       .profile_enable = enable_fn,
                                       .profile_end_trial = end_trial_fn,
                                       .profile_active = active_fn,
                                       .profile_disable = disable_fn,
                                       .settings_undo = undo_fn,
                                       .setting_changed = changed_fn,
                                       .load = load_fn,
                                       .save = save_fn};

static void tap_at(int16_t x, int16_t y)
{
    giii_input_event_t e = {.kind = GIII_IN_TOUCH, .phase = GIII_PH_DOWN, .x = x, .y = y};
    giii_shell_input(sh, &e);
    e.phase = GIII_PH_UP;
    giii_shell_input(sh, &e);
    giii_shell_tick(sh, now += 700000);
    (void)giii_shell_render(sh);
}

static bool tap(const char *text, int part)
{
    int16_t x, y;
    (void)giii_shell_render(sh);
    if (!giii_shell_find(sh, text, part, &x, &y)) {
        fprintf(stderr, "  no \"%s\" on %s\n", text, giii_shell_screen_name(giii_shell_screen(sh)));
        return false;
    }
    (void)giii_shell_render(sh);
    tap_at(x, y);
    return true;
}

static bool has_row(const char *text)
{
    const giii_shell_row_t *rows;
    size_t n = giii_shell_rows(sh, &rows);
    for (size_t i = 0; i < n; i++) {
        if (strstr(rows[i].title, text) != NULL || strstr(rows[i].sub, text) != NULL) {
            return true;
        }
    }
    return false;
}

static void test_shell_flow(void)
{
    boot(true);
    lib_add("dev.giiicon.profiles.night", night);
    lib_add("dev.giiicon.profiles.left", lefty);
    CHECK(giii_settings_load(S, loader, NULL, NULL) == GIII_OK);
    giii_shell_prefs_t p = {
        .lang = GIII_LANG_JA, .scale = 1, .volume = 60, .brightness = 70, .first_run_done = true};
    save_fn(NULL, "shell.prefs", &p, sizeof(p));
    giii_canvas_init(&screen, px, 320, 240, 320);
    sh = giii_shell_create(&shops, &screen);
    giii_shell_tick(sh, now);
    pushed_gen = 0;
    push();

    /* the owner's own volume: a profile will not override it */
    CHECK(tap("設定", 0) && tap("音", 0) && tap("音量", 1));
    CHECK(I("sound.volume") == 50 && origin("sound.volume") == GIII_SL_USER);
    giii_shell_home(sh);

    /* night: the plan says what changes and what stays the owner's */
    CHECK(tap("ライブラリ", 0) && tap("Night", 0) && tap("適用する", 0));
    CHECK(giii_shell_screen(sh) == GIII_SCR_PROFILE_PLAN);
    CHECK(has_row("70 → 25") && has_row("動きを減らす") && has_row("あなたが選んだ値のまま"));
    CHECK(has_row("50 (15)"));
    CHECK(tap("有効にする", 0));
    CHECK(I("display.brightness") == 25 && giii_shell_prefs(sh)->brightness == 25);
    CHECK(giii_shell_prefs(sh)->volume == 50 && giii_shell_prefs(sh)->reduced_motion);

    /* left-handed needs a trial: not confirmed -> back */
    giii_shell_home(sh);
    CHECK(tap("ライブラリ", 0) && tap("Left-handed", 0) && tap("適用する", 0));
    CHECK(has_row("試してから確定"));
    CHECK(tap("有効にする", 0));
    CHECK(giii_shell_screen(sh) == GIII_SCR_PROFILE_TRY && giii_shell_prefs(sh)->left_handed);
    giii_shell_tick(sh, now += GIII_THEME_TRY_US + 1000000);
    CHECK(giii_shell_screen(sh) != GIII_SCR_PROFILE_TRY && !giii_shell_prefs(sh)->left_handed);
    CHECK(I("input.left_handed") == 0 && S->st.nactive == 1);
    /* HOME during a trial: back too */
    CHECK(tap("適用する", 0) && tap("有効にする", 0));
    CHECK(giii_shell_prefs(sh)->left_handed);
    giii_shell_home(sh);
    CHECK(!giii_shell_prefs(sh)->left_handed && giii_shell_screen(sh) == GIII_SCR_HOME);
    /* kept */
    CHECK(tap("ライブラリ", 0) && tap("Left-handed", 0) && tap("適用する", 0) &&
          tap("有効にする", 0));
    CHECK(tap("この設定を使う", 0));
    CHECK(giii_shell_prefs(sh)->left_handed && S->st.nactive == 2 && !S->trial);

    /* Settings > profiles: undo the last change, disable night */
    giii_shell_home(sh);
    CHECK(tap("設定", 0) && tap("設定プロファイル", 0));
    CHECK(has_row("Night") && has_row("Left-handed"));
    CHECK(tap("直前の変更を元に戻す", 0));
    CHECK(!giii_shell_prefs(sh)->left_handed && S->st.nactive == 1);
    CHECK(tap("Night", 0));
    CHECK(S->st.nactive == 0 && giii_shell_prefs(sh)->brightness == 70);
    CHECK(has_row("有効なプロファイルはありません"));
    giii_shell_home(sh); /* HOME is always there: no setting can take it away */
    CHECK(giii_shell_screen(sh) == GIII_SCR_HOME);
    giii_shell_destroy(sh);
    sh = NULL;
}

int main(void)
{
    S = calloc(1, sizeof(*S));
    RUN(test_layers_and_merge);
    RUN(test_what_a_profile_cannot_do);
    RUN(test_what_is_skipped);
    RUN(test_migration);
    RUN(test_plan_trial_and_undo);
    RUN(test_power_cut_during_change);
    RUN(test_export_allow_list);
    RUN(test_app_settings);
    RUN(test_legacy_profile);
    RUN(test_sample_profiles);
    RUN(test_restart_reads_profiles_back);
    RUN(test_shell_flow);
    giii_memfs_free(&mem);
    free(S);
    TEST_EXIT();
}
