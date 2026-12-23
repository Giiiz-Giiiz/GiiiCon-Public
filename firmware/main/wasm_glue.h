/*
 * Firmware side of the WASM runtime (#9): the host functions reach the real
 * compositor, audio service and camera service. Not verified on hardware.
 */
#pragma once

#include "giii/audio/service.h"
#include "giii/camera/camera.h"
#include "giii/core/supervisor.h"
#include "giii/gfx/compositor.h"
#include "giii/hal/board.h"
#include "giii/wasm/runtime.h"

typedef struct {
    giii_supervisor_t *sup;
    giii_comp_t *comp; /* NULL without a display */
    giii_audio_t *audio;
    giii_camera_t *camera; /* NULL on boards without one */
    giii_board_t *board;
} wasm_glue_config_t;

void wasm_glue_start(const wasm_glue_config_t *cfg);
/* The host functions, shared with the Lua runtime (#10) so both return the same things. */
const giii_wasm_host_t *wasm_glue_host(void);
void wasm_glue_set_services(const giii_wasm_host_t *services);
/* The app launched with `desc` draws into `canvas` instead of the screen (a Home widget, #25);
 * NULL: the screen again. The canvas stays the caller's. */
void wasm_glue_set_surface(const giii_app_desc_t *desc, giii_canvas_t *canvas);
