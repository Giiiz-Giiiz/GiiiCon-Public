#pragma once
#include "giii/storage/service.h"
#include <stdbool.h>
#include <stdint.h>
void sd_glue_start(giii_storage_t *storage);
void sd_glue_poll(int64_t now_us);
const giii_fs_t *sd_glue_fs(void);
bool sd_glue_present(void);
bool sd_glue_readonly(void);
bool sd_glue_busy(void);
/* Explicit owner action: export the entire card (all app private data included). */
giii_err_t sd_glue_drive(bool on);
bool sd_glue_exported(void);
giii_err_t sd_glue_retry(void);
/* Explicit owner action: erase the card and mount the empty file system. */
giii_err_t sd_glue_format(void);
