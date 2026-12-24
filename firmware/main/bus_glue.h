/*
 * Firmware side of the external hardware SDK (#26): the Bus Broker over the real connectors
 * (Port A I2C on its own controller, Port B / C GPIO, Port C UART, the BUS_EN 5 V switch), the
 * hardware profile in force (buttons and encoders into the input router, declared I2C devices
 * probed and listed), and the device registry the apps and the supervisor look features up in.
 * Not verified on hardware.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/bus.h"
#include "giii/core/supervisor.h"
#include "giii/hal/board.h"
#include "giii/input/input.h"
#include "giii/shell/shell.h"
#include "giii/storage/save.h"

typedef struct {
    giii_board_t *board;
    giii_input_router_t *input;
    giii_saves_t *saves; /* which hardware profile is in force */
    bool hardware_test;  /* GPIO9 is the measurement marker */
    bool pocket_pad;     /* Port B / C pins are the Pocket pad's buttons */
} bus_glue_config_t;

void bus_glue_start(const bus_glue_config_t *cfg);
void bus_glue_poll(int64_t now_us);
giii_bus_t *bus_glue_bus(void);
giii_devreg_t *bus_glue_devices(void);
/* The supervisor's feature query: the board's, then what devices and providers add. */
giii_feature_status_t bus_glue_feature(void *board, const char *name);
/* An app ended: its leases and features go (the Lua runtime does it too; native apps rely
 * on this). */
void bus_glue_app_gone(giii_owner_t owner);
/* Sleep / OS update: every lease ends, the 5 V goes off. */
void bus_glue_suspend(const char *why);

/* A profile package with hardware.json: what applying it would do (nothing changes). */
bool bus_glue_is_hardware(const char *pkg);
int bus_glue_plan(const char *pkg, giii_sh_plan_row_t *rows, uint8_t max, uint8_t *n);
int bus_glue_apply(const char *pkg);
