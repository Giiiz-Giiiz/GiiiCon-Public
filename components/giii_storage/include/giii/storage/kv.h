/*
 * Small per-app key/value store on top of a save slot. Changes stay in RAM
 * and are committed in batches (explicitly, when the minimum interval has
 * passed, or before suspend / low battery), so frequently changing state such
 * as pet progress is not written to flash on every tick (#7).
 */
#pragma once

#include "giii/storage/save.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_KV_KEY_MAX 32
#define GIII_KV_VALUE_MAX 1024
#define GIII_KV_MAX_ENTRIES 64
#define GIII_KV_SCHEMA 1

typedef struct {
    char key[GIII_KV_KEY_MAX + 1];
    uint16_t len;
    uint8_t *value;
} giii_kv_entry_t;

typedef struct {
    giii_saves_t *saves;
    char slot[GIII_SAVE_SLOT_MAX + 1];
    giii_kv_entry_t entries[GIII_KV_MAX_ENTRIES];
    uint16_t count;
    bool dirty;
    int64_t last_commit_us;
    int64_t min_interval_us;
    uint32_t commits;
} giii_kv_t;

/* Loads the store; a missing slot is an empty store, a corrupt one is GIII_ERR_CORRUPT. */
giii_err_t giii_kv_open(giii_kv_t *kv, giii_saves_t *saves, const char *slot,
                        int64_t min_interval_us);
void giii_kv_close(giii_kv_t *kv);
giii_err_t giii_kv_get(const giii_kv_t *kv, const char *key, void *buf, uint16_t cap,
                       uint16_t *len);
giii_err_t giii_kv_set(giii_kv_t *kv, const char *key, const void *value, uint16_t len);
giii_err_t giii_kv_erase(giii_kv_t *kv, const char *key);
giii_err_t giii_kv_commit(giii_kv_t *kv, int64_t now_us);
/* Commits only if dirty and min_interval_us has elapsed since the last commit. */
giii_err_t giii_kv_commit_if_due(giii_kv_t *kv, int64_t now_us);

#ifdef __cplusplus
}
#endif
