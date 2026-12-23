/*
 * Between the settings (#24) and the shell (#22): plan rows for the plan screen, the
 * effective settings as shell preferences, and the owner's changes into their own layer.
 * Portable; firmware/main/shell_glue.c and the host tests use the same code.
 */
#pragma once

#include "giii/settings.h"
#include "giii/shell/shell.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A plan as the shell shows it (labels in the shell's language). */
void giii_sset_plan_rows(const giii_settings_t *s, const giii_plan_t *plan, uint8_t lang,
                         giii_sh_plan_row_t *rows, uint8_t max, uint8_t *n);
/* The shell's preferences with the effective settings applied over `base`. */
void giii_sset_prefs(const giii_settings_t *s, const giii_shell_prefs_t *base,
                     giii_shell_prefs_t *out);
/* The owner changed `key` to `value` (text) in the shell. */
giii_err_t giii_sset_changed(giii_settings_t *s, const char *key, const char *value);

#ifdef __cplusplus
}
#endif
