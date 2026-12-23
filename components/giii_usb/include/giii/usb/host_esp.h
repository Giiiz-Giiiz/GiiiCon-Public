/*
 * USB host side (#21) on the OTG build: one external device on the port (no hubs). The host
 * task enumerates it, reads its configuration and, for HID, its report descriptor, then waits:
 * the OS decides (class, power budget) and accepts or refuses it. Accepted HID devices stream
 * input reports. Everything reaches the OS task through giii_usbh_poll().
 *
 * Not verified on hardware.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_USBH_ATTACH = 1, /* a device is enumerated; accept or refuse it */
    GIII_USBH_REPORT = 2, /* an input report from an accepted HID device */
    GIII_USBH_GONE = 3,   /* unplugged */
    GIII_USBH_ERROR = 4,  /* enumeration or a transfer failed (data: the reason) */
} giii_usbh_kind_t;

#define GIII_USBH_REPORT_MAX 64
#define GIII_USBH_RDESC_MAX 512

typedef struct {
    uint8_t kind;
    uint8_t cls; /* the interface class the OS would drive (HID 0x03, audio 0x01, ...) */
    uint16_t vid, pid;
    uint16_t max_ma; /* bMaxPower */
    uint16_t len;
    uint8_t data[GIII_USBH_REPORT_MAX];
} giii_usbh_event_t;

/* Installs the host library on the OTG PHY (the device stack must be down). */
giii_err_t giii_usbh_start(void);
/* Closes the device, uninstalls the library and frees the PHY. */
void giii_usbh_stop(void);
bool giii_usbh_poll(giii_usbh_event_t *ev);
/* The HID report descriptor of the attached device (valid after ATTACH). */
const uint8_t *giii_usbh_report_desc(size_t *len);
/* The OS's answer to ATTACH. A refused device stays unclaimed (and unpowered when `power_off`). */
void giii_usbh_accept(bool ok, bool power_off);

#ifdef __cplusplus
}
#endif
