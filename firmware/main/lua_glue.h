/*
 * Firmware side of the Lua runtime (#10): the bindings reach the same compositor,
 * audio and camera glue as WASM (wasm_glue.c), plus the app's own save slots, sensor
 * subscriptions and the microphone. Installed packages become a bundle at launch.
 * Not verified on hardware.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/audio/service.h"
#include "giii/core/supervisor.h"
#include "giii/lua/runtime.h"
#include "giii/pkg/pkgmgr.h"
#include "giii/sensor/sensor.h"
#include "giii/storage/service.h"

typedef struct {
    giii_supervisor_t *sup;
    giii_storage_t *storage; /* NULL without a mounted file system */
    giii_sensors_t *sensors;
    giii_audio_t *audio; /* NULL when the audio service did not start */
} lua_glue_config_t;

void lua_glue_start(const lua_glue_config_t *cfg);
giii_lua_runtime_t *lua_glue_runtime(void);
/* The app services (shared with the native runtime, #11). */
const giii_lua_host_t *lua_glue_host(void);
/* Bundles the package's .lua files and those of its declared dependencies (#8). */
giii_err_t lua_glue_bundle(giii_pkgmgr_t *pm, const giii_launch_info_t *li, uint8_t **img,
                           size_t *len, char *why, size_t why_len);
/* Every sensor sample (main.c): the latest one per subscription is what giii.sensors.read sees. */
void lua_glue_sensor_sample(giii_owner_t owner, uint16_t sub, const giii_sensor_sample_t *s);
/* giii_lua_reload on the Lua stack (USB developer session). */
giii_err_t lua_glue_reload(giii_owner_t app, const uint8_t *img, size_t len, char *why,
                           size_t why_len);
/* Fewest unused bytes of the Lua stack since the last reset (boot suite). */
size_t lua_glue_stack_min_free(bool reset);
/* Frame ticks for the foreground Lua app (timers and giii.on('tick')). */
void lua_glue_poll(int64_t now_us);
