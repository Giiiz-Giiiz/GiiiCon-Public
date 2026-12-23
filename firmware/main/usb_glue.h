/*
 * Firmware side of the USB companion (#20): transport, management server,
 * on-device prompts, and (USB OTG builds) the import volume over mass storage.
 */
#pragma once

#include "giii/trust.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/supervisor.h"
#include "giii/gfx/compositor.h"
#include "giii/hal/board.h"
#include "giii/pkg/pkgmgr.h"
#include "giii/storage/fs.h"

typedef struct {
    giii_supervisor_t *sup;
    giii_comp_t *comp; /* NULL without a display: prompts are then declined */
    const giii_fs_t *pkgfs;
    const giii_fs_t *sysfs;
    giii_board_t *board;
    giii_trust_t *trust; /* Native Trust given at install is recorded here (#6 / #11) */
} usb_glue_config_t;

void usb_glue_start(const usb_glue_config_t *cfg);
void usb_glue_poll(int64_t now_us);
/* A system prompt is open: input goes to it, not to apps. */
bool usb_glue_modal(void);
/* A touch released on a prompt: pressed at (x0, y0) at `pressed_at` (esp_timer µs), released at
 * (x1, y1). Answers only when both ends are on the same button and the press began after the
 * prompt had been up for a moment, so a finger already on the screen never answers. */
void usb_glue_tap(int x0, int y0, int x1, int y1, int64_t pressed_at);
void usb_glue_home(void); /* HOME while a prompt is open = decline */
/* The OS's package manager (NULL until started). Writes only from the OS task. */
giii_pkgmgr_t *usb_glue_pkgmgr(void);
/* Verifies and starts an installed app (shared by the shell and the companion's RUN). */
int usb_glue_launch(const char *id, char *why, size_t why_len);
uint8_t usb_glue_link(void);    /* giii_usb_link_t of the companion connection */
bool usb_glue_drive_on(void);   /* the import volume is exported to a PC */
bool usb_glue_msc_busy(void);   /* the import volume is exported, checked or imported */
int usb_glue_drive(bool on);    /* start / finish the USB drive export (#20) */
int usb_glue_sd_drive(bool on); /* explicit owner action: all SD data, including private data */
bool usb_glue_sd_drive_on(void);
