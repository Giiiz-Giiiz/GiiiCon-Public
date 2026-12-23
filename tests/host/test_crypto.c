#include "giii/crypto.h"
#include "giii_test.h"
#include "monocypher-ed25519.h"

static void hexcheck(const void *data, size_t len, const char *want)
{
    uint8_t d[32];
    char hex[65];
    giii_sha256(data, len, d);
    giii_hex(d, 32, hex);
    if (strcmp(hex, want) != 0) {
        fprintf(stderr, "sha256 mismatch: %s != %s\n", hex, want);
        giii_test_failures++;
    }
}

static void test_sha256_vectors(void)
{
    /* FIPS 180-4 / NIST example vectors */
    hexcheck("", 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    hexcheck("abc", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    hexcheck(m, strlen(m), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    static uint8_t million[1000000];
    memset(million, 'a', sizeof(million));
    hexcheck(million, sizeof(million),
             "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    /* Incremental updates of odd sizes give the same digest. */
    giii_sha256_t c;
    giii_sha256_init(&c);
    for (size_t off = 0; off < sizeof(million);) {
        size_t n = (off % 97) + 1;
        if (off + n > sizeof(million)) {
            n = sizeof(million) - off;
        }
        giii_sha256_update(&c, million + off, n);
        off += n;
    }
    uint8_t a[32], b[32];
    giii_sha256_final(&c, a);
    giii_sha256(million, sizeof(million), b);
    CHECK(memcmp(a, b, 32) == 0);
}

static void unhex(const char *h, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        sscanf(h + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

static void test_ed25519_rfc8032(void)
{
    /* RFC 8032 section 7.1, TEST 2 (one-byte message 0x72) */
    uint8_t pub[32], sig[64], msg[1] = {0x72};
    unhex("3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", pub, 32);
    unhex("92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
          "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
          sig, 64);
    CHECK(giii_ed25519_verify(sig, pub, msg, 1));
    msg[0] ^= 1;
    CHECK(!giii_ed25519_verify(sig, pub, msg, 1));
    msg[0] ^= 1;
    sig[10] ^= 0x40;
    CHECK(!giii_ed25519_verify(sig, pub, msg, 1));
}

static void test_sign_verify_roundtrip(void)
{
    uint8_t seed[32] = {1, 2, 3}, sk[64], pk[32], sig[64];
    crypto_ed25519_key_pair(sk, pk, seed);
    crypto_ed25519_sign(sig, sk, (const uint8_t *)"package", 7);
    CHECK(giii_ed25519_verify(sig, pk, "package", 7));
    CHECK(!giii_ed25519_verify(sig, pk, "packagE", 7));
    CHECK(giii_ct_equal("abc", "abc", 3) && !giii_ct_equal("abc", "abd", 3));
}

int main(void)
{
    RUN(test_sha256_vectors);
    RUN(test_ed25519_rfc8032);
    RUN(test_sign_verify_roundtrip);
    TEST_EXIT();
}
