/*
 * USB mass storage export and import (#20).
 *
 * The PC and the firmware never mount the same FAT volume at the same time.
 * Exporting a volume is a state machine the device drives:
 *
 *   NORMAL -> QUIESCE (users of the volume stop: apps, recorder, CDC writes)
 *          -> UNMOUNT (flush, unmount)
 *          -> EXPORTED (the PC sees the medium)
 *          -> EJECTED (PC ejected it, the cable was pulled, or the owner pressed
 *                      "done" on the device; the medium is withdrawn from the PC)
 *          -> CHECK (remount; a volume that does not mount goes to FAILED)
 *          -> IMPORT (scan, validate; candidates wait for the owner's consent)
 *          -> NORMAL
 *
 * While the state is not NORMAL, giii_msc_acquire() refuses every other user
 * of the volume with the reason, so a game, a CDC install or a recording
 * cannot take the volume the PC holds.
 *
 * Import is two-phase: giii_import_scan() validates every file and lists what
 * could be installed; giii_import_apply() installs one candidate after the
 * owner agreed on the device. Unsigned VM packages and native code need
 * separate consent flags, so one "OK" can never cover both.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/pkg/pkgmgr.h"
#include "giii/storage/fs.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_MSC_NORMAL = 0,
    GIII_MSC_QUIESCE = 1,
    GIII_MSC_EXPORTED = 2,
    GIII_MSC_EJECTED = 3,
    GIII_MSC_CHECK = 4,
    GIII_MSC_IMPORT = 5,
    GIII_MSC_FAILED = 6, /* volume does not mount: reformat or retry from the device */
} giii_msc_state_t;

typedef struct {
    /* Ask everything that uses the volume to stop. GIII_ERR_AGAIN while still stopping,
     * GIII_OK when idle, another error (with why) to refuse the export. */
    giii_err_t (*quiesce)(void *ctx, char *why, size_t why_len);
    giii_err_t (*unmount)(void *ctx);         /* flush and unmount the firmware's FAT */
    giii_err_t (*mount)(void *ctx);           /* mount again (and repair what FAT can) */
    giii_err_t (*expose)(void *ctx, bool on); /* medium present / withdrawn for the PC */
    giii_err_t (*format)(void *ctx);
    /* Runs the import scan once the volume is mounted again (optional). */
    void (*import)(void *ctx, bool unclean);
    void (*state)(void *ctx, uint8_t state, const char *why);
    void *ctx;
} giii_msc_ops_t;

typedef struct {
    giii_msc_ops_t ops;
    uint8_t state;
    int64_t now_us;
    int64_t since_us;
    bool unclean; /* withdrawn without an eject: the PC may not have flushed */
    bool host_seen;
    char why[96];
    uint32_t exports, unclean_count, failures;
} giii_msc_t;

void giii_msc_init(giii_msc_t *m, const giii_msc_ops_t *ops);
/* The owner opened the transfer screen and chose "connect to PC". */
giii_err_t giii_msc_start(giii_msc_t *m, int64_t now_us, char *why, size_t why_len);

typedef enum {
    GIII_MSC_HOST_ATTACH = 1, /* the PC enumerated the LUN / read it */
    GIII_MSC_HOST_EJECT = 2,  /* SCSI START STOP UNIT (eject) or PREVENT removal cleared + eject */
    GIII_MSC_HOST_GONE = 3,   /* VBUS lost, bus reset or suspend while exported */
} giii_msc_host_t;

void giii_msc_host_event(giii_msc_t *m, uint8_t ev);
/* The owner pressed "done" on the device while the PC still holds the volume. */
void giii_msc_finish(giii_msc_t *m);
void giii_msc_tick(giii_msc_t *m, int64_t now_us);
/* From FAILED: reformat (import volume) or retry mounting. */
giii_err_t giii_msc_recover(giii_msc_t *m, bool format);
bool giii_msc_busy(const giii_msc_t *m);
/* Any other user of the volume asks first. GIII_ERR_BUSY with the reason while exported. */
giii_err_t giii_msc_acquire(const giii_msc_t *m, const char *who, char *why, size_t why_len);
const char *giii_msc_state_name(uint8_t state);

/* --- import ------------------------------------------------------------------------------- */

#define GIII_IMPORT_MAX 16

typedef enum {
    GIII_IMPORT_READY = 0,     /* valid package, waiting for consent */
    GIII_IMPORT_PARTIAL = 1,   /* .part / zero size / torn copy: left alone */
    GIII_IMPORT_AUX = 2,       /* OS helper files (._*, .DS_Store, Thumbs.db...): ignored */
    GIII_IMPORT_CORRUPT = 3,   /* failed container / hash / manifest checks */
    GIII_IMPORT_NOT_PKG = 4,   /* not a .giii file */
    GIII_IMPORT_INSTALLED = 5, /* applied */
    GIII_IMPORT_REJECTED = 6,  /* package manager refused it (why) */
} giii_import_status_t;

#define GIII_IMPORT_OK_UNSIGNED 0x01u /* owner accepted an unsigned VM package */
#define GIII_IMPORT_OK_NATIVE 0x02u   /* owner trusted native code (separate prompt) */
#define GIII_IMPORT_OK_PUBLISHER 0x04u

typedef struct {
    char name[64]; /* file name on the volume */
    uint8_t status;
    uint32_t size;
    char id[65];
    char version[32];
    char name_en[65];
    uint8_t type;
    bool is_signed;
    bool native;
    char key[GIII_PKG_KEY_ID_MAX + 1];
    uint8_t sha256[GIII_SHA256_LEN]; /* the archive the owner was asked about */
    char why[128];
} giii_import_item_t;

typedef struct {
    giii_import_item_t items[GIII_IMPORT_MAX];
    uint8_t count;
    uint8_t ready, partial, aux, corrupt, not_pkg, overflow;
} giii_import_list_t;

/* Lists and validates the files in `dir` of the exported volume (nothing is installed). */
giii_err_t giii_import_scan(const giii_fs_t *vol, const char *dir, bool unclean,
                            giii_import_list_t *out);
/* Code that runs outside the VM sandbox (native ELF, extensions): its own consent. */
bool giii_usb_is_native(const giii_manifest_t *mf);
/* Which consent flags the item needs (GIII_IMPORT_OK_*). */
uint32_t giii_import_needs(const giii_import_item_t *it);
/*
 * Copies the file into the package manager's staging area, re-verifies it there (the copy is
 * what gets installed) and installs it. On success the file is moved to `dir`/done on the
 * volume; when the package manager refuses it, to `dir`/rejected with a .txt reason.
 */
giii_err_t giii_import_apply(const giii_fs_t *vol, const char *dir, giii_pkgmgr_t *pm,
                             giii_import_item_t *it, uint32_t consent);

#ifdef __cplusplus
}
#endif
