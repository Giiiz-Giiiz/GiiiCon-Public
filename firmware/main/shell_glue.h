/*
 * Firmware side of the consumer shell (#22): the shell's ops reach the package
 * manager, the index, the supervisor, audio, the PMIC and Wi-Fi. The shell is
 * the screen whenever no app is in the foreground. Not verified on hardware.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "giii/audio/service.h"
#include "giii/camera/camera.h"
#include "giii/core/supervisor.h"
#include "giii/gfx/compositor.h"
#include "giii/hal/board.h"
#include "giii/input/input.h"
#include "giii/net/wifi.h"
#include "giii/storage/save.h"
#include "giii/storage/service.h"
#include "giii/time/clock.h"
#include "giii/time/power.h"
#include "giii/trust.h"

typedef struct {
    giii_supervisor_t *sup;
    giii_comp_t *comp; /* NULL without a display */
    giii_audio_t *audio;
    giii_camera_t *camera;
    giii_wifi_t *wifi;
    giii_input_router_t *input; /* OS text session: passwords are marked secret */
    giii_power_t *power;
    giii_clock_t *clock;
    giii_board_t *board;
    const giii_fs_t *sysfs;
    giii_storage_t *media_storage; /* SD mount; OS-granted media handles */
    giii_saves_t *saves;           /* OS settings */
    giii_trust_t *trust;           /* Native Trust given in the shell (#11) */
    bool safe_mode;                /* safe boot (#28): the built-in look, no theme loaded */
} shell_glue_config_t;

void shell_glue_start(const shell_glue_config_t *cfg);
void shell_glue_poll(int64_t now_us);
bool shell_glue_visible(void);
void shell_glue_input(const giii_input_event_t *ev);
void shell_glue_home(void);
void shell_glue_notify(int err, const char *what);
/* A package changed outside the shell (store install): re-read what is on screen. OS task. */
void shell_glue_packages_changed(void);
/* The owner's portable settings as a profile.json (#24, allow-list: no secrets). */
size_t shell_glue_settings_export(char *out, size_t cap);
/* Settings > Recovery restarted the device into recovery: boot in safe mode (#28). */
bool shell_glue_recovery_requested(void);
/* For the extension glue (#25): the owner's language, Home on screen, opening an app or a
 * built-in screen for a replacement Home, and the share chooser. */
uint8_t shell_glue_lang(void);
bool shell_glue_at_home(void);
int shell_glue_launch(const char *id);
void shell_glue_open(uint8_t screen);
void shell_glue_choose(const char *what, const char names[][48], uint8_t n);

/* OS/SDK dispatcher only. The app receives a handle, never a filesystem path.
 * Existing files only; READ or READ|WRITE. Cancellation returns AGAIN. */
int shell_glue_pick(giii_owner_t owner, uint32_t flags,
                    void (*done)(void *ctx, int err, giii_handle_t handle), void *ctx);
