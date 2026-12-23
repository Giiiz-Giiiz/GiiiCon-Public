/*
 * Power-loss-safe save slots (#7).
 *
 * Each write creates a new generation file "<slot>.<gen>.sav" with a header
 * (magic, generation, schema version, length, payload CRC, header CRC), syncs
 * it, and only then prunes older generations. Nothing relies on FAT rename
 * being atomic. Reads return the newest generation whose header and payload
 * verify; a torn or corrupt newest file falls back to the previous one and
 * says so. If files exist but none verifies, the result is GIII_ERR_CORRUPT —
 * an explicit recovery request, never garbage presented as a valid save.
 */
#pragma once

#include "giii/storage/fs.h"
#include "giii/storage/path.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_SAVE_SLOT_MAX 24
#define GIII_SAVE_HEADER_SIZE 32
#define GIII_SAVE_MAX_GENERATIONS 16

typedef struct {
    const giii_fs_t *fs;
    char dir[GIII_PATH_MAX];
    uint8_t keep; /* generations kept after a successful write (>= 2) */
} giii_saves_t;

typedef struct {
    uint32_t generation;
    uint32_t schema;
    uint32_t length;
    bool fell_back;        /* a newer generation existed but did not verify */
    uint8_t invalid_newer; /* how many newer generations were skipped */
} giii_save_info_t;

typedef struct {
    uint16_t removed_torn; /* incomplete files from interrupted writes */
    uint16_t quarantined;  /* complete files that fail CRC (media corruption) -> .bad */
    uint16_t pruned;       /* surplus old generations */
} giii_save_reconcile_t;

giii_err_t giii_saves_init(giii_saves_t *s, const giii_fs_t *fs, const char *dir, uint8_t keep);
giii_err_t giii_save_check_slot(const char *slot);
giii_err_t giii_save_write(giii_saves_t *s, const char *slot, uint32_t schema, const void *data,
                           uint32_t len);
/* GIII_ERR_OVERFLOW when `cap` is too small; info->length then holds the size needed. */
giii_err_t giii_save_read(giii_saves_t *s, const char *slot, void *buf, uint32_t cap,
                          giii_save_info_t *info);
/* Reads one specific generation (rollback after a failed update / migration). */
giii_err_t giii_save_read_generation(giii_saves_t *s, const char *slot, uint32_t generation,
                                     void *buf, uint32_t cap, giii_save_info_t *info);
/* Lists valid generations, newest first. Returns the count. */
/* The newest generation whose schema is <= max_schema: after an OS rollback (#28) the
 * older OS reads what it wrote itself, not what a newer OS wrote since. INCOMPATIBLE when
 * only newer schemas are left. */
giii_err_t giii_save_read_compatible(giii_saves_t *s, const char *slot, uint32_t max_schema,
                                     void *buf, uint32_t cap, giii_save_info_t *info);
size_t giii_save_generations(giii_saves_t *s, const char *slot, uint32_t *gens, size_t max);
giii_err_t giii_save_delete(giii_saves_t *s, const char *slot);
/* Startup repair: delete torn files, quarantine corrupt ones, prune surplus. */
giii_err_t giii_save_reconcile(giii_saves_t *s, giii_save_reconcile_t *report);

/*
 * Migration (#7 「任意の更新でセーブ変換を勝手に成功扱いにしない」): converts the
 * newest save to `target_schema` and writes it as a new generation, so the
 * pre-migration generation remains readable for rollback. A save from a newer
 * schema than the app understands is refused (GIII_ERR_INCOMPATIBLE).
 */
typedef giii_err_t (*giii_save_migrate_fn)(void *ctx, uint32_t from_schema, const void *in,
                                           uint32_t in_len, void *out, uint32_t out_cap,
                                           uint32_t *out_len);
giii_err_t giii_save_migrate(giii_saves_t *s, const char *slot, uint32_t target_schema,
                             giii_save_migrate_fn fn, void *ctx, void *scratch_in,
                             void *scratch_out, uint32_t scratch_cap);

#ifdef __cplusplus
}
#endif
