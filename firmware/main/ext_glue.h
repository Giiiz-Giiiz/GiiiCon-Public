/*
 * Firmware side of the extension points (#25): the registry is built from each installed
 * package's contributes.json; Home widgets run as Lua apps drawing into their own surfaces;
 * giii.share goes to a share target or viewer the owner picks; a kept replacement Home is
 * started whenever the built-in Home would show. Not verified on hardware.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/supervisor.h"
#include "giii/shell/shell.h"
#include "giii/storage/save.h"

typedef struct {
    giii_supervisor_t *sup;
    giii_saves_t *saves; /* the owner's choices; NULL: not kept over a restart */
    bool safe_mode;      /* no widgets, launcher or jobs from packages (#28) */
} ext_glue_config_t;

void ext_glue_start(const ext_glue_config_t *cfg);
/* at_home: the built-in Home is on screen (widgets run, a kept launcher starts) */
void ext_glue_poll(int64_t now_us, bool at_home);
/* The shell's extension ops (Settings > Extensions, Home widgets, the chooser). */
void ext_glue_shell_ops(giii_shell_ops_t *ops);
/* home.widgets changed (settings, a profile): the packages whose widgets come first. */
void ext_glue_widget_order(const char *pkgs);
/* The home.widgets value that moves Settings > Extensions item i one place up. */
giii_err_t ext_glue_widget_up(uint32_t i, char *pkgs, size_t cap);
/* HOME was pressed: a replacement Home in front goes away for the built-in shell. */
void ext_glue_home(void);
/* giii.share from an app (the Lua host). */
giii_err_t ext_glue_share(giii_owner_t from, const char *action, const char *type, const char *data,
                          size_t len);
