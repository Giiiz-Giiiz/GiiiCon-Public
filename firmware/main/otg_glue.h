/*
 * Firmware side of the USB OTG modes (#21): the mode state machine over the real stack (TinyUSB
 * device modes, the ESP-IDF host library), the 5 V switch (AW9523B USB_OTG_EN), external HID
 * devices into the input router, and the apps' HID / MIDI output leases. Not verified on
 * hardware.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/core/supervisor.h"
#include "giii/hal/board.h"
#include "giii/input/input.h"
#include "giii/time/power.h"

typedef struct {
    giii_supervisor_t *sup;
    giii_input_router_t *input; /* external HID devices (host mode) */
    giii_board_t *board;        /* the IO expander's 5 V switch */
    giii_power_t *power;        /* VBUS from outside */
} otg_glue_config_t;

void otg_glue_start(const otg_glue_config_t *cfg);
void otg_glue_poll(int64_t now_us);
/* Settings > USB */
int otg_glue_request(uint8_t mode);
uint8_t otg_glue_mode(void);
uint8_t otg_glue_modes(void); /* bit = mode the owner can choose */
bool otg_glue_sending(void);
/* May the device sleep (no transfer or switch running)? */
bool otg_glue_sleep_ok(char *why, size_t why_len);
/* The app services (Lua): an output lease, and what it sends. kind: giii_usb_lease_kind_t. */
giii_err_t otg_glue_lease(giii_owner_t o, uint8_t kind, bool on);
giii_err_t otg_glue_send(giii_owner_t o, uint8_t what, const uint8_t *data, size_t len);
