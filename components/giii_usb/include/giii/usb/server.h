/*
 * USB management server ("giii.usb", #20): the device end of the companion
 * protocol. The transport (USB-Serial/JTAG or TinyUSB CDC) feeds bytes in and
 * gets frames out; the package manager receives, verifies and commits.
 *
 * Trust ladder (a charging cable alone exposes nothing):
 *   CHARGE   no HELLO yet: every frame but HELLO is refused
 *   HELLO    protocol agreed: PING, INFO (name and protocol only), PAIR
 *   PAIRED   the owner approved this PC on the device: LIST, RUN, transfers;
 *            every change or data export is confirmed on the device
 *   DEV      explicit developer session (approved on the device, expires):
 *            installs of unsigned VM packages, uninstalls, backups and logs
 *            need no per-operation prompt. Native code still asks, unless the
 *            session was opened with the separate native trust approval.
 * Pairing lasts for the connection: unplugging, a host reset (DTR drop) or BYE
 * returns to CHARGE, aborts transfers and withdraws a pending prompt.
 *
 * Requests are retried by the companion with the same id; non-idempotent
 * commands are de-duplicated so a retry never installs twice. Transfers are
 * chunked with explicit offsets, so a lost or repeated chunk only rewinds.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/pkg/pkgmgr.h"
#include "giii/usb/proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_USB_PROTO_MIN 1
#define GIII_USB_PROTO_MAX 1

typedef enum {
    GIII_USBC_PING = 0x00,
    GIII_USBC_HELLO = 0x01,
    GIII_USBC_INFO = 0x02,
    GIII_USBC_PAIR = 0x03,
    GIII_USBC_DEV = 0x04, /* {"minutes":1..60,"native":bool} */
    GIII_USBC_BYE = 0x05,
    GIII_USBC_CANCEL = 0x06, /* {"req":id} or {"xfer":id} */
    GIII_USBC_LIST = 0x10,   /* {"from":i} */
    GIII_USBC_INSTALL = 0x11,
    GIII_USBC_UNINSTALL = 0x12,
    GIII_USBC_RUN = 0x13,
    GIII_USBC_LOGS = 0x14,
    GIII_USBC_BACKUP = 0x15,
    GIII_USBC_RESTORE = 0x16,
    /* OS (#28): {"size":n,"sha256":hex,"header":hex of the 224-byte GOS1 header}; approved
     * on the device -> {"xfer":x,"chunk":c}; the DATA frames carry the whole image file */
    GIII_USBC_OS_UPDATE = 0x17,
    GIII_USBC_OS_KEY = 0x18, /* {"pub":hex,"revoke":bool}: the owner's own OS signing key */
    /* {} -> {"ok":true,"profile":{...}}: the owner's portable settings (#24), confirmed on
     * the device; secrets and per-device values are never in it */
    GIII_USBC_SETTINGS_EXPORT = 0x19,
    GIII_USBC_UPLOAD = 0x20, /* {"size":n,"sha256":hex} -> {"xfer":x,"chunk":c} */
    GIII_USBC_DATA = 0x21,   /* RESP to a DATA frame: {"next":offset} */
    GIII_USBC_READ = 0x22,   /* {"xfer":x,"offset":o} -> DATA frame */
    GIII_USBC_CLOSE = 0x23,  /* {"xfer":x} */
    /* events */
    GIII_USBE_PENDING = 0x80, /* {"req":id,"awaiting":"device"} */
    GIII_USBE_LOG = 0x81,     /* {"t":us,"lvl":"I","tag":..,"msg":..} */
    GIII_USBE_STATE = 0x82,   /* {"link":..,"op":..} */
    GIII_USBE_LOG_LOST = 0x83,
} giii_usb_cmd_t;

typedef enum {
    GIII_USB_LINK_CHARGE = 0,
    GIII_USB_LINK_HELLO = 1,
    GIII_USB_LINK_PAIRED = 2,
    GIII_USB_LINK_DEV = 3,
} giii_usb_link_t;

typedef enum {
    GIII_USB_ASK_PAIR = 1,
    GIII_USB_ASK_DEV = 2,
    GIII_USB_ASK_DEV_NATIVE = 3, /* developer session that may also install native code */
    GIII_USB_ASK_INSTALL = 4,    /* signed VM package / theme / profile */
    GIII_USB_ASK_INSTALL_UNSIGNED = 5,
    GIII_USB_ASK_INSTALL_NATIVE = 6, /* code that runs outside the VM sandbox */
    GIII_USB_ASK_UNINSTALL = 7,
    GIII_USB_ASK_EXPORT = 8, /* app data leaves the device (backup) */
    GIII_USB_ASK_RESTORE = 9,
    GIII_USB_ASK_OS_UPDATE = 10, /* replace the OS (the previous one stays until it commits) */
    GIII_USB_ASK_OS_KEY = 11,    /* trust (or revoke) an owner's OS signing key */
    GIII_USB_ASK_SETTINGS_EXPORT = 12, /* the device's portable settings go to the PC */
} giii_usb_ask_t;

typedef struct {
    uint8_t ask; /* giii_usb_ask_t */
    uint32_t token;
    char subject[66]; /* package id, or the PC's name */
    char detail[160];
} giii_usb_confirm_t;

typedef struct {
    char name[32];
    char os_version[32];
    char board[32];
    uint32_t sdk;
    uint32_t security_version;
    bool safe_mode;
    char update[112]; /* the last OS update: phase and versions, or why it was refused */
} giii_usb_devinfo_t;

typedef struct {
    giii_pkgmgr_t *pm;
    giii_err_t (*write)(void *ctx, const uint8_t *data, size_t len);
    void (*confirm)(void *ctx, const giii_usb_confirm_t *c); /* answer: giii_usb_answer() */
    void (*confirm_withdrawn)(void *ctx, uint32_t token);
    giii_err_t (*run)(void *ctx, const char *id, char *why, size_t why_len);
    /* true while the volume packages and backups live on is exported (MSC) */
    bool (*volume_busy)(void *ctx, char *why, size_t why_len);
    void (*devinfo)(void *ctx, giii_usb_devinfo_t *out);
    void (*state)(void *ctx, uint8_t link, const char *op); /* the device screen follows this */
    /* A package went in. `native_approved`: the owner gave Native Trust for it (its own
     * prompt, or the developer session's native approval): record it in the trust store. */
    void (*installed)(void *ctx, const giii_manifest_t *mf, bool native_approved);
    /* OS updates (#28); NULL os_check: not offered. os_check validates a header (board,
     * signature, versions) and describes it for the prompt; the image then streams through
     * os_begin / os_write / os_finish (verified and made the boot slot: the device restarts
     * on its own). os_abort undoes an unfinished stream. */
    giii_err_t (*os_check)(void *ctx, const uint8_t *header, size_t len, char *detail, size_t cap);
    giii_err_t (*os_begin)(void *ctx, char *why, size_t why_len);
    giii_err_t (*os_write)(void *ctx, const uint8_t *data, size_t len, char *why, size_t why_len);
    giii_err_t (*os_finish)(void *ctx, char *why, size_t why_len);
    void (*os_abort)(void *ctx);
    giii_err_t (*os_key)(void *ctx, const uint8_t pub[32], bool revoke, char *why, size_t why_len);
    /* settings export (#24); NULL: not offered. Returns bytes of profile.json (0: failed). */
    size_t (*settings_export)(void *ctx, char *out, size_t cap);
    /* guard the log ring (giii_usb_server_log may run on any task); optional */
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    void *ctx;
    uint16_t max_payload;   /* 0 = GIII_USBP_MAX_PAYLOAD */
    uint32_t max_upload;    /* bytes, 0 = 32 MB */
    const char *staging;    /* directory for transfers on pm->fs, default "/staging" */
    uint32_t log_ring_size; /* bytes, 0 = 2048 */
} giii_usb_server_config_t;

#define GIII_USB_MAX_XFERS 2
#define GIII_USB_OS_HEADER 224u /* GIII_OTA_HEADER_LEN */
#define GIII_USB_DEDUP 8
#define GIII_USB_DEDUP_RESP 96

typedef struct {
    bool used;
    bool upload;
    bool os; /* streams into the inactive OS slot instead of a file */
    uint16_t id;
    uint32_t size, next;
    int fd;
    char path[64];
    uint8_t want_sha[32];
    uint8_t got_sha[32];
    bool done;
    int64_t last_us;
    void *sha; /* giii_sha256_t, heap */
} giii_usb_xfer_t;

typedef struct {
    uint16_t id;
    uint16_t cmd;
    bool pending;
    uint16_t len;
    uint8_t resp[GIII_USB_DEDUP_RESP];
} giii_usb_dedup_t;

typedef struct {
    bool active;
    uint32_t token;
    uint16_t req;
    uint16_t cmd;
    uint8_t ask;
    int64_t deadline_us;
    uint16_t xfer;
    bool keep_data, replace, native;
    uint32_t minutes;
    uint32_t size;
    uint8_t sha[32];
    char id[66];
} giii_usb_pending_t;

typedef struct {
    giii_usb_server_config_t cfg;
    giii_usbp_dec_t *dec; /* heap */
    uint8_t *out;         /* heap, one frame */
    uint8_t link;
    uint16_t max_payload; /* negotiated */
    uint8_t proto;
    int64_t now_us;
    int64_t dev_until_us;
    bool dev_native;
    bool logs_on;
    uint8_t *log_ring;
    uint32_t log_head, log_tail, log_lost;
    giii_usb_pending_t pending;
    uint32_t next_token;
    uint16_t next_xfer;
    giii_usb_xfer_t xfers[GIII_USB_MAX_XFERS];
    giii_usb_dedup_t dedup[GIII_USB_DEDUP];
    uint8_t dedup_next;
    char op[48];
    /* stats */
    uint32_t requests, refused, timeouts;
} giii_usb_server_t;

giii_err_t giii_usb_server_init(giii_usb_server_t *s, const giii_usb_server_config_t *cfg);
void giii_usb_server_deinit(giii_usb_server_t *s);
/* Bytes from the transport. */
void giii_usb_server_feed(giii_usb_server_t *s, const uint8_t *data, size_t len, int64_t now_us);
/* The PC went away (unplug, DTR drop): back to CHARGE, transfers aborted, prompt withdrawn. */
void giii_usb_server_disconnect(giii_usb_server_t *s);
/* Timeouts (transfers, prompts, developer session) and log draining. */
void giii_usb_server_tick(giii_usb_server_t *s, int64_t now_us);
/* The owner's answer to a prompt shown through cfg.confirm. Stale tokens are ignored. */
giii_err_t giii_usb_answer(giii_usb_server_t *s, uint32_t token, bool approved);
/* Queues a log line for the companion (only while it subscribed in a developer session). */
void giii_usb_server_log(giii_usb_server_t *s, char level, const char *tag, const char *msg,
                         int64_t t_us);
uint8_t giii_usb_server_link(const giii_usb_server_t *s);
const char *giii_usb_link_name(uint8_t link);

#ifdef __cplusplus
}
#endif
