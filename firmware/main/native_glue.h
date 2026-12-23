/*
 * Firmware side of native ELF apps (#11): Espressif elf_loader loads and relocates the
 * code; imports resolve only against the GiiiCon native ABI. The crash guard keeps the
 * running native app's id in RTC memory: if the device resets while it is set (panic,
 * watchdog, a task that did not stop), that app is disabled until it is reinstalled.
 * Not verified on hardware.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/supervisor.h"
#include "giii/lua/runtime.h"
#include "giii/native/runtime.h"
#include "giii/storage/fs.h"

typedef struct {
    giii_supervisor_t *sup;
    const giii_lua_host_t *services; /* lua_glue's host: the same app services */
    const giii_fs_t *sysfs;          /* the disabled list (NULL: kept in RAM only) */
    bool safe_mode;                  /* safe boot (#28): no native code at all */
} native_glue_config_t;

void native_glue_start(const native_glue_config_t *cfg);
void native_glue_poll(int64_t now_us);
/* The package id disabled at this boot after a crash ("" if none), for the shell. */
const char *native_glue_disabled_now(void);
/* Owner's re-enable (Settings or a reinstall). */
void native_glue_enable(const char *id);
/* The crash guard disabled this app (now or at an earlier boot). */
bool native_glue_disabled(const char *id);
