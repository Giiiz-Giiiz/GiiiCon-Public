/*
 * libFuzzer target: the OS image header (#28). The fuzzer's bytes are signed with a test
 * key first (seeded, not a real key), so the checks after the signature are reached too:
 * board, versions, security floor, sizes. An accepted header must fit the slot.
 */
#include <monocypher-ed25519.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "giii/ota/ota.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static giii_ota_keyring_t ring;
    static uint8_t sk[64], pk[32];
    if (ring.count == 0) {
        uint8_t seed[32];
        memset(seed, 0x51, sizeof(seed));
        crypto_ed25519_key_pair(sk, pk, seed);
        (void)giii_ota_keyring_add(&ring, pk, GIII_OTA_KEY_OFFICIAL);
    }
    uint8_t buf[GIII_OTA_HEADER_LEN];
    if (size > sizeof(buf)) {
        size = sizeof(buf);
    }
    memcpy(buf, data, size);
    bool sign = size == sizeof(buf) && (data[0] & 1u) != 0;
    if (sign) {
        giii_ota_key_id(pk, buf + 140);
        crypto_ed25519_sign(buf + 160, sk, buf, 160);
    }
    giii_ota_policy_t p = {.board = "m5stack-cores3",
                           .version = "0.1.0",
                           .security_floor = 1,
                           .settings_schema = 1,
                           .slot_size = 1u << 20,
                           .keys = &ring};
    giii_ota_header_t h;
    char why[200];
    if (giii_ota_parse_header(buf, size, &p, &h, why, sizeof(why)) == GIII_OK) {
        if (h.image_len == 0 || h.image_len > p.slot_size || h.security_version < 1 ||
            strcmp(h.board, p.board) != 0 || !sign) {
            __builtin_trap();
        }
    }
    return 0;
}
