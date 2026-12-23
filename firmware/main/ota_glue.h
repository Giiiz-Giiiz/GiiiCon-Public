/*
 * Firmware side of OS updates, rollback and safe boot (#28). The update core
 * (components/giii_ota) runs on esp_ota_* with the bootloader's app rollback; its record,
 * the owner's OS keys and the boot failure counter live in NVS.
 *
 * Boot: ota_glue_early() before the OS starts (counts failed boots, finishes what a reset
 * interrupted), ota_glue_decide() once the settings were read (safe mode, or the rollback
 * of a trial OS that cannot read them), ota_glue_poll() from the main loop (the health
 * check commits a trial; a restart after an update). Not verified on hardware.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "giii/measure.h"
#include "giii/usb/server.h"

typedef struct {
    bool settings_corrupt; /* the OS settings could not be read (not merely absent) */
    bool storage_ok;       /* internal storage mounted: required for a commit */
    /* the owner's physical safe-mode request: polled for a moment at boot (power key) */
    bool (*safe_key)(void);
    bool recovery_requested; /* Settings > Recovery > restart into recovery */
} ota_glue_decide_t;

void ota_glue_early(void);
void ota_glue_decide(const ota_glue_decide_t *in);
bool ota_glue_safe_mode(void);
const char *ota_glue_safe_why(void);
/* Something the owner should know after this boot ("" if none): a rollback, an
 * interrupted update, a committed one. */
const char *ota_glue_notice(void);
void ota_glue_poll(int64_t now_us);
/* An update being written over USB: percent + 1 (0 = none), for the shell. */
uint8_t ota_glue_progress(void);
/* USB OS updates and owner keys (usb_glue). */
void ota_glue_usb(giii_usb_server_config_t *cfg);
void ota_glue_devinfo(giii_usb_devinfo_t *d);
void ota_glue_selftest(giii_measure_t *m);
