#include "giii/storage/secret.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "monocypher.h"

#define ENVELOPE 44u /* GSE1, XChaCha20 nonce, Poly1305 tag */
static const uint8_t MAGIC[] = {'G', 'S', 'E', '1'};

static giii_err_t context(giii_saves_t *s, const giii_secret_provider_t *p, const char *slot,
                          uint8_t *ad, size_t *ad_len)
{
    if (s == NULL || s->fs == NULL || p == NULL || p->key == NULL ||
        giii_save_check_slot(slot) != GIII_OK) {
        return GIII_ERR_INVALID_ARG;
    }
    /* Never allow secrets in an ordinary app backup or the shared media tree. */
    if (strncmp(s->dir, "/secrets/", 9) != 0 || giii_path_check_relative(s->dir + 9) != GIII_OK) {
        return GIII_ERR_DENIED;
    }
    int n =
        snprintf((char *)ad, GIII_PATH_MAX + GIII_SAVE_SLOT_MAX + 16, "GSE1:%s:%s", s->dir, slot);
    if (n < 0 || n >= GIII_PATH_MAX + GIII_SAVE_SLOT_MAX + 16) {
        return GIII_ERR_INVALID_ARG;
    }
    *ad_len = (size_t)n;
    return GIII_OK;
}

giii_err_t giii_secret_write(giii_saves_t *s, const giii_secret_provider_t *p, const char *slot,
                             const void *plain, size_t len)
{
    uint8_t ad[GIII_PATH_MAX + GIII_SAVE_SLOT_MAX + 16];
    size_t ad_len;
    giii_err_t err = context(s, p, slot, ad, &ad_len);
    if (err != GIII_OK) {
        return err;
    }
    if (p->random == NULL || len > GIII_SECRET_MAX || (len != 0 && plain == NULL)) {
        return GIII_ERR_INVALID_ARG;
    }
    uint8_t *record = malloc(ENVELOPE + len);
    if (record == NULL) {
        return GIII_ERR_NO_MEM;
    }
    uint8_t key[32] = {0};
    memcpy(record, MAGIC, sizeof(MAGIC));
    err = p->key(p->ctx, key);
    if (err == GIII_OK) {
        err = p->random(p->ctx, record + 4, 24);
    }
    if (err == GIII_OK) {
        crypto_aead_lock(record + ENVELOPE, record + 28, key, record + 4, ad, ad_len, plain, len);
        err = giii_save_write(s, slot, 1, record, (uint32_t)(ENVELOPE + len));
    }
    crypto_wipe(key, sizeof(key));
    crypto_wipe(record, ENVELOPE + len);
    free(record);
    return err;
}

giii_err_t giii_secret_read(giii_saves_t *s, const giii_secret_provider_t *p, const char *slot,
                            void *plain, size_t cap, size_t *len)
{
    if (len != NULL) {
        *len = 0;
    }
    if (plain == NULL || len == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    crypto_wipe(plain, cap);
    uint8_t ad[GIII_PATH_MAX + GIII_SAVE_SLOT_MAX + 16];
    size_t ad_len;
    giii_err_t err = context(s, p, slot, ad, &ad_len);
    if (err != GIII_OK) {
        return err;
    }
    uint8_t *record = malloc(ENVELOPE + GIII_SECRET_MAX);
    if (record == NULL) {
        return GIII_ERR_NO_MEM;
    }
    uint8_t key[32] = {0};
    giii_save_info_t info = {0};
    err = giii_save_read(s, slot, record, ENVELOPE + GIII_SECRET_MAX, &info);
    if (err == GIII_OK &&
        (info.schema != 1 || info.length < ENVELOPE || memcmp(record, MAGIC, sizeof(MAGIC)) != 0)) {
        err = GIII_ERR_CORRUPT;
    }
    if (err == GIII_OK && info.length - ENVELOPE > cap) {
        err = GIII_ERR_OVERFLOW;
    }
    if (err == GIII_OK) {
        err = p->key(p->ctx, key);
    }
    if (err == GIII_OK) {
        if (crypto_aead_unlock(plain, record + 28, key, record + 4, ad, ad_len, record + ENVELOPE,
                               info.length - ENVELOPE) != 0) {
            err = GIII_ERR_CORRUPT;
        } else {
            *len = info.length - ENVELOPE;
        }
    }
    if (err != GIII_OK) {
        crypto_wipe(plain, cap);
    }
    crypto_wipe(key, sizeof(key));
    crypto_wipe(record, ENVELOPE + GIII_SECRET_MAX);
    free(record);
    return err;
}
