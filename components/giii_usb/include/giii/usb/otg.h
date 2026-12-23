/*
 * USB OTG modes (#21): what the one USB-C port is at any moment.
 *
 *   CHARGE      enumerates nothing (power only; also the safe state after a failure)
 *   SYNC        CDC management + mass storage import volume (#20)
 *   CONTROLLER  CDC + HID gamepad / keyboard: the device is a PC's controller
 *   MIDI        CDC + USB-MIDI 1.0: the device is a MIDI controller
 *   HOST        the device powers the port and reads an external HID / MIDI device
 *
 * One state machine owns the port. A change first stops what uses the current mode (an MSC
 * export, transfers, app leases), then reconfigures the stack and the 5 V switch; a failure
 * lands in CHARGE, never in a half-configured state. Apps cannot change the mode or
 * re-initialise the stack: they can only ask for an output lease (HID / MIDI) in a mode the
 * owner chose, while in the foreground, with GIII_PERM_HID_OUTPUT, and the OS shows that
 * input is being sent for as long as the lease lasts.
 *
 * Endpoint plans are checked against the controller's limits (ESP32-S3: 6 endpoints besides
 * EP0, at most 5 IN endpoints including EP0 at once), and every class is never enumerated at
 * the same time. Built on one PHY: USB-Serial/JTAG and OTG do not run together (builds with
 * the JTAG console have only CHARGE and the JTAG companion port).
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
    GIII_USB_MODE_CHARGE = 0,
    GIII_USB_MODE_SYNC = 1,
    GIII_USB_MODE_CONTROLLER = 2,
    GIII_USB_MODE_MIDI = 3,
    GIII_USB_MODE_HOST = 4,
    GIII_USB_MODE_COUNT
} giii_usb_mode_t;

const char *giii_usb_mode_name(uint8_t mode); /* "charge", "sync", ... */
int giii_usb_mode_find(const char *name);

/* --- endpoint plans and descriptors ----------------------------------------------------------- */

typedef enum {
    GIII_USB_FN_CDC = 1,
    GIII_USB_FN_MSC = 2,
    GIII_USB_FN_HID = 3,
    GIII_USB_FN_MIDI = 4,
    GIII_USB_FN_VENDOR = 5,
} giii_usb_fn_t;

typedef struct {
    uint8_t fn;    /* giii_usb_fn_t */
    uint8_t ep_in; /* endpoints (not EP0) */
    uint8_t ep_out;
    uint16_t periodic; /* bytes per 1 ms frame of interrupt / isochronous traffic */
} giii_usb_func_t;

#define GIII_USB_PLAN_MAX 6

typedef struct {
    giii_usb_func_t f[GIII_USB_PLAN_MAX];
    uint8_t n;
} giii_usb_plan_t;

typedef struct {
    uint8_t max_eps;       /* endpoints besides EP0 */
    uint8_t max_in;        /* IN endpoints besides EP0 active at once */
    uint16_t max_periodic; /* bytes per frame (full speed: 90 % of 1500) */
    uint16_t max_packet;   /* bulk / interrupt (full speed: 64) */
} giii_usb_caps_t;

/* ESP32-S3 OTG at full speed. */
void giii_usb_caps_esp32s3(giii_usb_caps_t *out);
/* The functions a mode enumerates (CHARGE and HOST: none). */
void giii_usb_plan_for(uint8_t mode, giii_usb_plan_t *out);
giii_err_t giii_usb_plan_check(const giii_usb_plan_t *p, const giii_usb_caps_t *caps, char *why,
                               size_t why_len);

/*
 * Checks a configuration descriptor (the bytes the device would send) before it is used: every
 * descriptor fits, wTotalLength and bNumInterfaces are right, endpoint addresses are unique and
 * their packet sizes and intervals are valid, and what it asks for fits `caps`. out (optional):
 * its plan, by interface class.
 */
giii_err_t giii_usb_desc_check(const uint8_t *cfg, size_t len, const giii_usb_caps_t *caps,
                               giii_usb_plan_t *out, char *why, size_t why_len);

/* --- the mode state machine ---------------------------------------------------------------------
 */

typedef enum {
    GIII_USB_LEASE_HID = 1,
    GIII_USB_LEASE_MIDI = 2,
} giii_usb_lease_kind_t;

typedef struct {
    /* Stop what uses the current mode (MSC export, transfers). GIII_ERR_AGAIN while stopping. */
    giii_err_t (*quiesce)(void *ctx, uint8_t from, char *why, size_t why_len);
    /* Reconfigure the stack and the 5 V switch for `mode` (CHARGE must always work). */
    giii_err_t (*apply)(void *ctx, uint8_t mode, char *why, size_t why_len);
    /* An app lost its output lease (mode change, background, cable pulled). */
    void (*revoked)(void *ctx, uint32_t owner, uint8_t kind);
    void (*changed)(void *ctx, uint8_t mode, const char *why);
    void *ctx;
} giii_usb_otg_ops_t;

typedef struct {
    bool otg;                /* the build carries the OTG device stack */
    bool host;               /* ... and the host stack */
    bool host_power;         /* the board can switch 5 V onto the port */
    uint16_t host_budget_ma; /* what an external device may draw (a design value) */
    giii_usb_caps_t caps;
} giii_usb_board_t;

typedef enum {
    GIII_USB_PH_IDLE = 0,
    GIII_USB_PH_QUIESCE = 1,
    GIII_USB_PH_APPLY = 2,
} giii_usb_phase_t;

#define GIII_USB_QUIESCE_US (5LL * 1000 * 1000) /* not stopped by then: CHARGE */

typedef struct {
    giii_usb_otg_ops_t ops;
    giii_usb_board_t board;
    uint8_t mode, target, phase;
    int64_t since;
    bool vbus_in;   /* something (a PC, a charger) powers the port */
    bool host_seen; /* in a device mode: the PC enumerated us */
    bool busy;      /* a transfer is running (no sleep, no switch without quiescing) */
    /* host mode: the attached external device */
    bool dev_attached;
    uint8_t dev_class;
    uint16_t dev_ma;
    /* the app output lease (one at a time) */
    uint32_t lease_owner;
    uint8_t lease_kind;
    uint32_t fails;
    char why[96];
} giii_usb_otg_t;

#define GIII_USB_NO_OWNER 0xffffu

void giii_usb_otg_init(giii_usb_otg_t *o, const giii_usb_otg_ops_t *ops,
                       const giii_usb_board_t *board);
/* The owner (Settings > USB) or the OS asks for a mode. Refusals say why; nothing changes. */
giii_err_t giii_usb_otg_request(giii_usb_otg_t *o, uint8_t mode, int64_t now_us, char *why,
                                size_t why_len);
void giii_usb_otg_tick(giii_usb_otg_t *o, int64_t now_us);
/* VBUS from outside appeared / went (a PC or a charger on the port). In HOST mode, VBUS from
 * outside means a PC was plugged in where a device was expected: the 5 V switch goes off. */
void giii_usb_otg_vbus(giii_usb_otg_t *o, bool present, int64_t now_us);
/* Device modes: the PC enumerated us (configured) / went away (suspend, reset, unplug). */
void giii_usb_otg_host_seen(giii_usb_otg_t *o, bool seen);
/*
 * HOST mode: an external device appeared. GIII_ERR_UNSUPPORTED for a class the OS does not
 * drive (the reason names it; a provider may take it later), GIII_ERR_QUOTA when it asks for
 * more current than the port gives (it is not powered).
 */
giii_err_t giii_usb_otg_attach(giii_usb_otg_t *o, uint8_t usb_class, uint16_t max_ma, char *why,
                               size_t why_len);
void giii_usb_otg_detach(giii_usb_otg_t *o);
void giii_usb_otg_set_busy(giii_usb_otg_t *o, bool busy);
/* May the device sleep now? false with the reason while a transfer or a switch runs. */
bool giii_usb_otg_sleep_ok(const giii_usb_otg_t *o, char *why, size_t why_len);

/* An app asks to send HID / MIDI. perms: what it was granted (needs GIII_PERM_HID_OUTPUT). */
giii_err_t giii_usb_otg_lease(giii_usb_otg_t *o, uint32_t owner, uint8_t kind, uint32_t perms,
                              bool foreground, char *why, size_t why_len);
void giii_usb_otg_release(giii_usb_otg_t *o, uint32_t owner);
/* The foreground app changed: a lease held by anyone else ends. */
void giii_usb_otg_foreground(giii_usb_otg_t *o, uint32_t owner);
/* Whether `owner` may send `kind` right now (lease held and a PC listening). */
bool giii_usb_otg_may_send(const giii_usb_otg_t *o, uint32_t owner, uint8_t kind);
/* Who is sending input to the PC (the indicator), GIII_USB_NO_OWNER when nobody. */
uint32_t giii_usb_otg_sending(const giii_usb_otg_t *o);

/* --- HID gamepad / keyboard (device side) ------------------------------------------------------
 */

#define GIII_USB_PAD_REPORT_ID 1
#define GIII_USB_KBD_REPORT_ID 2
#define GIII_USB_PAD_REPORT_LEN 8 /* id, 2 bytes buttons, hat, x, y, z, rz */
#define GIII_USB_KBD_REPORT_LEN 9 /* id, modifiers, reserved, 6 keys */
#define GIII_USB_HID_DESC_LEN 113 /* giii_usb_hid_descriptor() */

typedef struct {
    uint16_t buttons; /* bit n = button n+1 */
    int8_t hat;       /* -1 centred, 0..7 = N, NE, E, ... */
    int8_t x, y, z, rz;
} giii_usb_pad_t;

/* The report descriptor of the controller mode (gamepad + boot-like keyboard). */
const uint8_t *giii_usb_hid_descriptor(size_t *len);
void giii_usb_pad_pack(const giii_usb_pad_t *p, uint8_t out[GIII_USB_PAD_REPORT_LEN]);
void giii_usb_kbd_pack(uint8_t modifiers, const uint8_t keys[6],
                       uint8_t out[GIII_USB_KBD_REPORT_LEN]);

/* --- USB-MIDI 1.0 event packets
 * ------------------------------------------------------------------- */

/* One MIDI message (1..3 bytes, channel or system common / real time) as a 4-byte packet. */
giii_err_t giii_midi_pack(uint8_t cable, const uint8_t *msg, size_t len, uint8_t out[4]);

typedef struct {
    uint8_t status, data[2];
    uint8_t len; /* 1..3 */
    uint8_t cable;
} giii_midi_msg_t;

/* Decodes one packet from a device. SysEx packets are skipped (false); so are reserved ones. */
bool giii_midi_unpack(const uint8_t pkt[4], giii_midi_msg_t *out);

#ifdef __cplusplus
}
#endif
