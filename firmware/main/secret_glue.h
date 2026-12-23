/* OS-only credentials: not an application service or USB export source. */
#pragma once
#include "giii/net/wifi.h"
#include "giii/storage/fs.h"
/* Call before initializing RF/ADC: first provision uses the SAR entropy source. */
giii_err_t secret_glue_start(const giii_fs_t *fs);
giii_err_t secret_glue_wifi_save(giii_wifi_t *wifi);
giii_err_t secret_glue_wifi_load(giii_wifi_t *wifi);
giii_err_t secret_glue_clear(void);
