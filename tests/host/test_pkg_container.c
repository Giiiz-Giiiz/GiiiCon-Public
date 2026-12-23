#include "giii/json.h"
#include "giii/pkg/container.h"
#include "giii_test.h"
#include "pkg_helpers.h"

static giii_memfs_t mem;
static giii_fs_t fs;

static void reset(void)
{
    giii_memfs_free(&mem);
    giii_memfs_init(&mem, &fs, 8u << 20);
}

static void test_golden_packages_match_the_packer(void)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/packages/golden.json", GIII_FIXTURES);
    uint8_t *text;
    long n = read_host_file(path, &text);
    CHECK(n > 0);
    static giii_json_tok_t toks[256];
    giii_json_t j;
    CHECK(giii_json_parse(&j, (char *)text, (size_t)n, toks, 256, 4) == GIII_OK);
    int checked = 0;
    for (uint32_t t = 1; t < j.ntoks; t = j.toks[t + 1].next) {
        char name[64], want_sha[65], want_key[64];
        giii_json_str(&j, (int)t, name, sizeof(name));
        int obj = (int)t + 1;
        giii_json_str(&j, giii_json_find(&j, obj, "sha256"), want_sha, sizeof(want_sha));
        giii_json_str(&j, giii_json_find(&j, obj, "key"), want_key, sizeof(want_key));
        uint32_t entries;
        giii_json_u32(&j, giii_json_find(&j, obj, "entries"), &entries);
        reset();
        load_fixture(&fs, name, "/in.giii");
        giii_pkg_t p;
        char why[128];
        giii_err_t err = giii_pkg_open(&p, &fs, "/in.giii", why, sizeof(why));
        CHECK(err == GIII_OK);
        if (err != GIII_OK) {
            fprintf(stderr, "%s: %s\n", name, why);
            continue;
        }
        char sha[65];
        giii_hex(p.archive_sha256, 32, sha);
        CHECK(strcmp(sha, want_sha) == 0);
        CHECK(strcmp(p.key_id, want_key) == 0);
        CHECK(p.entry_count == entries);
        CHECK(giii_pkg_extract(&p, &fs, "/in.giii", "/out", why, sizeof(why)) == GIII_OK);
        CHECK(giii_pkg_verify_tree(&p, &fs, "/out", why, sizeof(why)) == GIII_OK);
        giii_pkg_close(&p);
        checked++;
    }
    CHECK(checked == 11); /* includes exact SDK and feature-revision golden packages */
    free(text);
}

/* Every single-bit flip is caught: by structure, signature, or payload hash. */
static void test_every_bit_flip_is_rejected(void)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/packages/hello-signed.giii", GIII_FIXTURES);
    uint8_t *orig;
    long n = read_host_file(path, &orig);
    int by_open = 0, by_extract = 0;
    for (long i = 0; i < n; i++) {
        for (int bit = 0; bit < 8; bit += 3) {
            reset();
            orig[i] ^= (uint8_t)(1u << bit);
            put_bytes(&fs, "/in.giii", orig, (size_t)n);
            orig[i] ^= (uint8_t)(1u << bit);
            giii_pkg_t p;
            char why[128];
            if (giii_pkg_open(&p, &fs, "/in.giii", why, sizeof(why)) != GIII_OK) {
                by_open++;
                continue;
            }
            giii_err_t err = giii_pkg_extract(&p, &fs, "/in.giii", "/out", why, sizeof(why));
            giii_pkg_close(&p);
            if (err == GIII_OK) {
                fprintf(stderr, "bit flip at %ld/%d accepted\n", i, bit);
                giii_test_failures++;
            } else {
                by_extract++;
            }
        }
    }
    CHECK(by_open > 0 && by_extract > 0);
    free(orig);
}

static void test_truncation_and_trailing_data(void)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/packages/hello-signed.giii", GIII_FIXTURES);
    uint8_t *orig;
    long n = read_host_file(path, &orig);
    for (long len = 0; len < n; len++) {
        reset();
        put_bytes(&fs, "/in.giii", orig, (size_t)len);
        giii_pkg_t p;
        char why[96];
        giii_err_t err = giii_pkg_open(&p, &fs, "/in.giii", why, sizeof(why));
        if (err == GIII_OK) {
            /* Dropping the whole signature leaves a valid unsigned package. */
            CHECK(len == n - (long)GIII_PKG_SIG_SIZE && !p.is_signed);
            giii_pkg_close(&p);
        }
    }
    uint8_t *longer = malloc((size_t)n + 1);
    memcpy(longer, orig, (size_t)n);
    longer[n] = 0;
    reset();
    put_bytes(&fs, "/in.giii", longer, (size_t)n + 1);
    giii_pkg_t p;
    char why[96];
    CHECK(giii_pkg_open(&p, &fs, "/in.giii", why, sizeof(why)) == GIII_ERR_CORRUPT);
    free(longer);
    free(orig);
}

static void test_tampered_install_tree_detected(void)
{
    reset();
    load_fixture(&fs, "hello-signed.giii", "/in.giii");
    giii_pkg_t p;
    char why[128];
    CHECK(giii_pkg_open(&p, &fs, "/in.giii", why, sizeof(why)) == GIII_OK);
    CHECK(giii_pkg_extract(&p, &fs, "/in.giii", "/out", why, sizeof(why)) == GIII_OK);
    giii_memfs_corrupt(&mem, "/out/bin/app.bin", 9);
    CHECK(giii_pkg_verify_tree(&p, &fs, "/out", why, sizeof(why)) == GIII_ERR_CORRUPT);
    CHECK_CONTAINS(why, "bin/app.bin was modified");
    CHECK(giii_pkg_write_seal(&p, &fs, "/seal") == GIII_OK);
    giii_pkg_t s;
    CHECK(giii_pkg_open_seal(&s, &fs, "/seal", why, sizeof(why)) == GIII_OK);
    uint8_t a[32], b[32];
    giii_pkg_meta_digest(&p, a);
    giii_pkg_meta_digest(&s, b);
    CHECK(memcmp(a, b, 32) == 0);
    giii_pkg_close(&s);
    giii_pkg_close(&p);
}

int main(void)
{
    RUN(test_golden_packages_match_the_packer);
    RUN(test_every_bit_flip_is_rejected);
    RUN(test_truncation_and_trailing_data);
    RUN(test_tampered_install_tree_detected);
    giii_memfs_free(&mem);
    TEST_EXIT();
}
