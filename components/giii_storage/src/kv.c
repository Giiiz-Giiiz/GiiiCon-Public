#include "giii/storage/kv.h"

#include <stdlib.h>
#include <string.h>

static giii_err_t check_key(const char *key)
{
    size_t n = key ? strlen(key) : 0;
    if (n == 0 || n > GIII_KV_KEY_MAX) {
        return GIII_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < n; i++) {
        char c = key[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
              c == '.')) {
            return GIII_ERR_INVALID_ARG;
        }
    }
    return GIII_OK;
}

static int find(const giii_kv_t *kv, const char *key)
{
    for (uint16_t i = 0; i < kv->count; i++) {
        if (strcmp(kv->entries[i].key, key) == 0) {
            return i;
        }
    }
    return -1;
}

static void clear(giii_kv_t *kv)
{
    for (uint16_t i = 0; i < kv->count; i++) {
        free(kv->entries[i].value);
    }
    memset(kv->entries, 0, sizeof(kv->entries));
    kv->count = 0;
}

static giii_err_t decode(giii_kv_t *kv, const uint8_t *p, uint32_t len)
{
    if (len < 2) {
        return GIII_ERR_CORRUPT;
    }
    uint16_t n = (uint16_t)(p[0] | (p[1] << 8));
    uint32_t off = 2;
    if (n > GIII_KV_MAX_ENTRIES) {
        return GIII_ERR_CORRUPT;
    }
    for (uint16_t i = 0; i < n; i++) {
        if (off + 1 > len) {
            return GIII_ERR_CORRUPT;
        }
        uint8_t klen = p[off++];
        if (klen == 0 || klen > GIII_KV_KEY_MAX || off + klen + 2 > len) {
            return GIII_ERR_CORRUPT;
        }
        char key[GIII_KV_KEY_MAX + 1];
        memcpy(key, p + off, klen);
        key[klen] = '\0';
        off += klen;
        uint16_t vlen = (uint16_t)(p[off] | (p[off + 1] << 8));
        off += 2;
        if (vlen > GIII_KV_VALUE_MAX || off + vlen > len || check_key(key) != GIII_OK) {
            return GIII_ERR_CORRUPT;
        }
        giii_err_t err = giii_kv_set(kv, key, p + off, vlen);
        if (err != GIII_OK) {
            return err;
        }
        off += vlen;
    }
    return off == len ? GIII_OK : GIII_ERR_CORRUPT;
}

giii_err_t giii_kv_open(giii_kv_t *kv, giii_saves_t *saves, const char *slot,
                        int64_t min_interval_us)
{
    memset(kv, 0, sizeof(*kv));
    giii_err_t err = giii_save_check_slot(slot);
    if (err != GIII_OK) {
        return err;
    }
    kv->saves = saves;
    memcpy(kv->slot, slot, strlen(slot) + 1);
    kv->min_interval_us = min_interval_us;
    giii_save_info_t info;
    uint32_t cap = 2 + GIII_KV_MAX_ENTRIES * (1 + GIII_KV_KEY_MAX + 2 + GIII_KV_VALUE_MAX);
    uint8_t *buf = malloc(cap);
    if (buf == NULL) {
        return GIII_ERR_NO_MEM;
    }
    err = giii_save_read(saves, slot, buf, cap, &info);
    if (err == GIII_ERR_NOT_FOUND) {
        free(buf);
        return GIII_OK;
    }
    if (err == GIII_OK && info.schema != GIII_KV_SCHEMA) {
        err = GIII_ERR_INCOMPATIBLE;
    }
    if (err == GIII_OK) {
        err = decode(kv, buf, info.length);
    }
    free(buf);
    kv->dirty = false;
    if (err != GIII_OK) {
        clear(kv);
    }
    return err;
}

void giii_kv_close(giii_kv_t *kv)
{
    clear(kv);
}

giii_err_t giii_kv_get(const giii_kv_t *kv, const char *key, void *buf, uint16_t cap, uint16_t *len)
{
    int i = check_key(key) == GIII_OK ? find(kv, key) : -1;
    if (i < 0) {
        return GIII_ERR_NOT_FOUND;
    }
    *len = kv->entries[i].len;
    if (kv->entries[i].len > cap) {
        return GIII_ERR_OVERFLOW;
    }
    memcpy(buf, kv->entries[i].value, kv->entries[i].len);
    return GIII_OK;
}

giii_err_t giii_kv_set(giii_kv_t *kv, const char *key, const void *value, uint16_t len)
{
    giii_err_t err = check_key(key);
    if (err != GIII_OK || len > GIII_KV_VALUE_MAX || (len > 0 && value == NULL)) {
        return err != GIII_OK ? err : GIII_ERR_INVALID_ARG;
    }
    int i = find(kv, key);
    if (i >= 0 && kv->entries[i].len == len && memcmp(kv->entries[i].value, value, len) == 0) {
        return GIII_OK; /* unchanged: no write needed */
    }
    uint8_t *copy = malloc(len ? len : 1);
    if (copy == NULL) {
        return GIII_ERR_NO_MEM;
    }
    memcpy(copy, value, len);
    if (i < 0) {
        if (kv->count >= GIII_KV_MAX_ENTRIES) {
            free(copy);
            return GIII_ERR_QUOTA;
        }
        i = kv->count++;
        memcpy(kv->entries[i].key, key, strlen(key) + 1);
    } else {
        free(kv->entries[i].value);
    }
    kv->entries[i].value = copy;
    kv->entries[i].len = len;
    kv->dirty = true;
    return GIII_OK;
}

giii_err_t giii_kv_erase(giii_kv_t *kv, const char *key)
{
    int i = check_key(key) == GIII_OK ? find(kv, key) : -1;
    if (i < 0) {
        return GIII_ERR_NOT_FOUND;
    }
    free(kv->entries[i].value);
    kv->entries[i] = kv->entries[kv->count - 1];
    memset(&kv->entries[kv->count - 1], 0, sizeof(kv->entries[0]));
    kv->count--;
    kv->dirty = true;
    return GIII_OK;
}

giii_err_t giii_kv_commit(giii_kv_t *kv, int64_t now_us)
{
    if (!kv->dirty) {
        return GIII_OK;
    }
    uint32_t size = 2;
    for (uint16_t i = 0; i < kv->count; i++) {
        size += 1 + (uint32_t)strlen(kv->entries[i].key) + 2 + kv->entries[i].len;
    }
    uint8_t *buf = malloc(size);
    if (buf == NULL) {
        return GIII_ERR_NO_MEM;
    }
    buf[0] = (uint8_t)kv->count;
    buf[1] = (uint8_t)(kv->count >> 8);
    uint32_t off = 2;
    for (uint16_t i = 0; i < kv->count; i++) {
        size_t klen = strlen(kv->entries[i].key);
        buf[off++] = (uint8_t)klen;
        memcpy(buf + off, kv->entries[i].key, klen);
        off += (uint32_t)klen;
        buf[off++] = (uint8_t)kv->entries[i].len;
        buf[off++] = (uint8_t)(kv->entries[i].len >> 8);
        memcpy(buf + off, kv->entries[i].value, kv->entries[i].len);
        off += kv->entries[i].len;
    }
    giii_err_t err = giii_save_write(kv->saves, kv->slot, GIII_KV_SCHEMA, buf, size);
    free(buf);
    if (err == GIII_OK) {
        kv->dirty = false;
        kv->last_commit_us = now_us;
        kv->commits++;
    }
    return err;
}

giii_err_t giii_kv_commit_if_due(giii_kv_t *kv, int64_t now_us)
{
    if (!kv->dirty || now_us - kv->last_commit_us < kv->min_interval_us) {
        return GIII_OK;
    }
    return giii_kv_commit(kv, now_us);
}
