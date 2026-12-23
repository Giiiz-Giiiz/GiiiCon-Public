/*
 * Device transports for the companion protocol (#20), chosen by Kconfig:
 *
 * - USB-Serial/JTAG: the protocol shares the ESP-IDF console port. Console
 *   text that slips between frames is noise to the companion's decoder; while
 *   a companion is connected the OS routes its log lines into LOG frames.
 * - TinyUSB (USB OTG): a CDC-ACM port for the protocol plus one mass storage
 *   LUN backed by the import partition (wear levelling). The medium is only
 *   "present" while the MSC state machine has exported it.
 *
 * Not verified on hardware.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"
#include "wear_levelling.h"

#ifdef __cplusplus
extern "C" {
#endif

giii_err_t giii_usb_esp_start(void);
/* Non-blocking; returns the number of bytes read. */
size_t giii_usb_esp_read(uint8_t *buf, size_t cap);
giii_err_t giii_usb_esp_write(const uint8_t *data, size_t len);
/* A companion has the port open (CDC DTR, or USB-Serial/JTAG sees the host polling). */
bool giii_usb_esp_connected(void);

bool giii_usb_esp_has_msc(void);
/* The PC enumerated the device (OTG); false on USB-Serial/JTAG. */
bool giii_usb_esp_host_mounted(void);
giii_err_t giii_usb_esp_msc_attach(wl_handle_t wl);
giii_err_t giii_usb_esp_msc_expose(bool on);
/* Next host event for the MSC state machine (GIII_MSC_HOST_*), 0 if none. */
uint8_t giii_usb_esp_msc_event(void);

/* --- USB OTG modes (#21) -------------------------------------------------------------------- */

/* The build drives the OTG controller (TinyUSB); false: the PHY is USB-Serial/JTAG's. */
bool giii_usb_esp_otg(void);
/* A device mode (giii_usb_mode_t below HOST): drop off the bus, then enumerate as it. */
giii_err_t giii_usb_esp_set_mode(uint8_t mode);
/* The configuration descriptor a device mode sends (checked at boot). */
const uint8_t *giii_usb_esp_config(uint8_t mode, size_t *len);
/* A HID report (first byte = report id) / a USB-MIDI packet. GIII_ERR_AGAIN: not polled yet. */
giii_err_t giii_usb_esp_hid_send(const uint8_t *report, size_t len);
giii_err_t giii_usb_esp_midi_send(const uint8_t pkt[4]);
/* Takes the device stack and its PHY down (for host mode) or brings them back (SYNC). */
giii_err_t giii_usb_esp_device(bool on);

#ifdef __cplusplus
}
#endif

/* A whole-card backend. Replace only while the medium is withdrawn. */
typedef struct {
    uint32_t blocks;
    uint16_t block_size;
    bool readonly;
    giii_err_t (*read)(void *ctx, uint64_t offset, void *buf, size_t len);
    giii_err_t (*write)(void *ctx, uint64_t offset, const void *buf, size_t len);
    void *ctx;
} giii_usb_esp_media_t;
giii_err_t giii_usb_esp_msc_media(const giii_usb_esp_media_t *media);
