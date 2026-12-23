#include "giii/json.h"
#include "giii_test.h"

static giii_json_tok_t toks[64];
static giii_json_t j;

static giii_err_t parse(const char *s)
{
    return giii_json_parse(&j, s, strlen(s), toks, 64, 8);
}

static void test_valid_and_lookup(void)
{
    const char *doc = "{\"id\":\"dev.x\",\"n\":42,\"arr\":[1,{\"k\":true},\"z\"],"
                      "\"name\":{\"ja\":\"\\u30cf\\u30ed\\u30fc\",\"en\":\"Hi\\n\"},\"e\":null}";
    CHECK(parse(doc) == GIII_OK);
    char buf[32];
    CHECK(giii_json_str(&j, giii_json_find(&j, 0, "id"), buf, sizeof(buf)) == GIII_OK &&
          strcmp(buf, "dev.x") == 0);
    uint32_t n;
    CHECK(giii_json_u32(&j, giii_json_find(&j, 0, "n"), &n) == GIII_OK && n == 42);
    int arr = giii_json_find(&j, 0, "arr");
    CHECK(j.toks[arr].count == 3);
    bool b;
    CHECK(giii_json_bool(&j, giii_json_find(&j, giii_json_index(&j, arr, 1), "k"), &b) == GIII_OK &&
          b);
    CHECK(giii_json_eq(&j, giii_json_index(&j, arr, 2), "z"));
    int name = giii_json_find(&j, 0, "name");
    CHECK(giii_json_str(&j, giii_json_find(&j, name, "ja"), buf, sizeof(buf)) == GIII_OK &&
          strcmp(buf, "ハロー") == 0);
    CHECK(giii_json_find(&j, 0, "missing") == -1);
    CHECK(giii_json_index(&j, arr, 3) == -1);
    CHECK(giii_json_str(&j, giii_json_find(&j, 0, "id"), buf, 3) == GIII_ERR_OVERFLOW);
    CHECK(parse("\"\\ud83d\\ude00\"") == GIII_OK); /* surrogate pair */
    CHECK(parse(" [ ] ") == GIII_OK && parse("-0.5e+3") == GIII_OK);
}

static void test_rejects(void)
{
    static const char *const bad[] = {
        "",
        "{",
        "{\"a\":1,}",
        "[1,]",
        "{\"a\" 1}",
        "{'a':1}",
        "[01]",
        "[1.]",
        "[.5]",
        "[1e]",
        "[+1]",
        "nul",
        "[true false]",
        "{\"a\":1} x",
        "\"\x01\"",
        "\"\\x\"",
        "\"\\ud800\"",
        "\"\\udc00\"",
        "\"\\u12\"",
        "\"\xc0\xaf\"",
        "\"\xed\xa0\x80\"",
        "\"\xff\"",
        "{\"a\":1,\"a\":2}",
        "[[[[[[[[[[1]]]]]]]]]]",
        "\"\\u0000\"",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        giii_err_t err = parse(bad[i]);
        char out[16];
        if (err == GIII_OK && j.toks[0].type == GIII_JSON_STRING &&
            giii_json_str(&j, 0, out, sizeof(out)) != GIII_OK) {
            continue; /* rejected when extracted (embedded NUL) */
        }
        if (err == GIII_OK) {
            fprintf(stderr, "accepted bad json #%zu\n", i);
            giii_test_failures++;
        }
    }
    uint32_t n;
    CHECK(parse("[-1, 1.5, 4294967296]") == GIII_OK);
    CHECK(giii_json_u32(&j, 1, &n) == GIII_ERR_INVALID_ARG);
    CHECK(giii_json_u32(&j, 2, &n) == GIII_ERR_INVALID_ARG);
    CHECK(giii_json_u32(&j, 3, &n) == GIII_ERR_OVERFLOW);
}

static void test_token_limit(void)
{
    char big[400];
    strcpy(big, "[");
    for (int i = 0; i < 100; i++) {
        strcat(big, i ? ",1" : "1");
    }
    strcat(big, "]");
    CHECK(giii_json_parse(&j, big, strlen(big), toks, 64, 8) == GIII_ERR_OVERFLOW);
}

int main(void)
{
    RUN(test_valid_and_lookup);
    RUN(test_rejects);
    RUN(test_token_limit);
    TEST_EXIT();
}
