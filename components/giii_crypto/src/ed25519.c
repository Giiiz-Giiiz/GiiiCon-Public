#include "giii/crypto.h"
#include "monocypher-ed25519.h"

bool giii_ed25519_verify(const uint8_t sig[GIII_ED25519_SIG_LEN],
                         const uint8_t pub[GIII_ED25519_PUB_LEN], const void *msg, size_t len)
{
    return crypto_ed25519_check(sig, pub, msg, len) == 0;
}
