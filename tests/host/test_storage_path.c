#include "giii/storage/path.h"
#include "giii_test.h"

static void test_valid_paths(void)
{
    char out[GIII_PATH_MAX];
    CHECK(giii_path_build(GIII_AREA_DATA, "dev.example.game", "saves/slot 1.bin", out,
                          sizeof(out)) == GIII_OK);
    CHECK(strcmp(out, "/data/dev.example.game/saves/slot 1.bin") == 0);
    CHECK(giii_path_build(GIII_AREA_CACHE, "dev.example.game", NULL, out, sizeof(out)) == GIII_OK);
    CHECK(strcmp(out, "/cache/dev.example.game") == 0);
    CHECK(giii_path_build(GIII_AREA_DATA, "dev.example.game", "Pet.JSON", out, sizeof(out)) ==
          GIII_OK);
    CHECK(strcmp(out, "/data/dev.example.game/pet.json") == 0); /* case folded like FAT */
}

static void test_traversal_and_aliases_rejected(void)
{
    static const char *const bad[] = {
        "../other/save",
        "a/../../b",
        "/etc/passwd",
        "a//b",
        "a/",
        ".",
        "..",
        "a\\b",
        "c:x",
        "x.",
        "x ",
        " x",
        "con",
        "NUL.txt",
        "a/lpt1/b",
        "\x01ctrl",
        "é",
        "",
        "a/b/c/d/e/f/g",
        "tab\tname",
        "q?",
        "star*",
        "pipe|x",
        "lt<",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        if (giii_path_check_relative(bad[i]) == GIII_OK) {
            fprintf(stderr, "accepted bad path [%s]\n", bad[i]);
            giii_test_failures++;
        }
    }
    char longp[GIII_REL_PATH_MAX + 2];
    memset(longp, 'a', sizeof(longp) - 1);
    longp[sizeof(longp) - 1] = '\0';
    CHECK(giii_path_check_relative(longp) == GIII_ERR_INVALID_ARG);
}

static void test_package_ids(void)
{
    CHECK(giii_path_check_package_id("dev.example.game") == GIII_OK);
    CHECK(giii_path_check_package_id("../x") != GIII_OK);
    CHECK(giii_path_check_package_id("Dev.Example") != GIII_OK);
    CHECK(giii_path_check_package_id("a..b") != GIII_OK);
    CHECK(giii_path_check_package_id("dev/example") != GIII_OK);
    char out[8];
    CHECK(giii_path_build(GIII_AREA_DATA, "dev.example.game", "x", out, sizeof(out)) ==
          GIII_ERR_OVERFLOW);
}

int main(void)
{
    RUN(test_valid_paths);
    RUN(test_traversal_and_aliases_rejected);
    RUN(test_package_ids);
    TEST_EXIT();
}
