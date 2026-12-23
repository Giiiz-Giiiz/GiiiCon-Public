/*
 * Between the extension registry (#25) and the shell's screens: what Settings > Extensions
 * lists, and the question "which app gets this?" when an app shares something.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "giii/ext.h"
#include "giii/shell/shell.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The i-th contribution on the device (in registry order; stable while the registry's
 * generation is). lang: giii_lang_t. h: its handle (may be NULL). */
bool giii_ext_sh_item(const giii_ext_registry_t *r, uint32_t i, uint8_t lang, giii_sh_ext_t *out,
                      giii_ext_handle_t *h);
giii_err_t giii_ext_sh_toggle(giii_ext_registry_t *r, uint32_t i);

/* An app shared something and waits for the owner's answer. */
typedef struct {
    bool pending;
    uint32_t sender;
    uint8_t point; /* GIII_EP_FILE_VIEWER for "giii.view", else GIII_EP_SHARE_TARGET */
    char action[32], type[32];
    char data[257];
    uint16_t len;
    giii_ext_handle_t cand[GIII_SH_CHOICES];
    uint8_t n;
} giii_ext_share_t;

/*
 * Starts a share: the candidates for its type become `names` (n of them). When the owner
 * chose a default for the type, *to is it and nothing is asked (*ask false). Otherwise *ask:
 * show the chooser, then giii_ext_share_answer. GIII_ERR_NOT_FOUND: nobody takes it.
 * GIII_ERR_BUSY: another share waits for an answer.
 */
giii_err_t giii_ext_share_begin(const giii_ext_registry_t *r, giii_ext_share_t *s, uint32_t sender,
                                const char *action, const char *type, const char *data, size_t len,
                                uint8_t lang, char names[GIII_SH_CHOICES][48], uint8_t *n,
                                bool *ask, giii_ext_handle_t *to);
/* The owner's answer (i < 0: cancelled, nothing is sent). always: the default for the type. A
 * candidate removed in between is refused (GIII_ERR_NOT_FOUND). */
giii_err_t giii_ext_share_answer(giii_ext_registry_t *r, giii_ext_share_t *s, int i, bool always,
                                 giii_ext_handle_t *to);

#ifdef __cplusplus
}
#endif
