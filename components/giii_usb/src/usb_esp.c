#include "sdkconfig.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "giii/usb/esp.h"
#include "giii/usb/msc.h"
#include "giii/usb/otg.h"

static const char *TAG = "giii.usb";

#if CONFIG_GIII_USB_TRANSPORT_JTAG

#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"

giii_err_t giii_usb_esp_start(void)
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.rx_buffer_size = 4096;
    cfg.tx_buffer_size = 4096;
    if (usb_serial_jtag_driver_install(&cfg) != ESP_OK) {
        return GIII_ERR_IO;
    }
    /* Console writes now go through the same driver, so a frame is never split by printf. */
    usb_serial_jtag_vfs_use_driver();
    ESP_LOGI(TAG, "companion protocol on USB-Serial/JTAG");
    return GIII_OK;
}

size_t giii_usb_esp_read(uint8_t *buf, size_t cap)
{
    int n = usb_serial_jtag_read_bytes(buf, (uint32_t)cap, 0);
    return n > 0 ? (size_t)n : 0;
}

giii_err_t giii_usb_esp_write(const uint8_t *data, size_t len)
{
    if (!usb_serial_jtag_is_connected()) {
        return GIII_ERR_UNAVAILABLE;
    }
    int n = usb_serial_jtag_write_bytes(data, len, pdMS_TO_TICKS(100));
    return n == (int)len ? GIII_OK : GIII_ERR_TIMEOUT;
}

bool giii_usb_esp_connected(void)
{
    return usb_serial_jtag_is_connected();
}

bool giii_usb_esp_has_msc(void)
{
    return false;
}

bool giii_usb_esp_host_mounted(void)
{
    return false;
}

giii_err_t giii_usb_esp_msc_attach(wl_handle_t wl)
{
    (void)wl;
    return GIII_ERR_UNSUPPORTED;
}

giii_err_t giii_usb_esp_msc_expose(bool on)
{
    (void)on;
    return GIII_ERR_UNSUPPORTED;
}

uint8_t giii_usb_esp_msc_event(void)
{
    return 0;
}

bool giii_usb_esp_otg(void)
{
    return false; /* the PHY belongs to USB-Serial/JTAG (the console) */
}

giii_err_t giii_usb_esp_set_mode(uint8_t mode)
{
    return mode == GIII_USB_MODE_CHARGE ? GIII_OK : GIII_ERR_UNSUPPORTED;
}

const uint8_t *giii_usb_esp_config(uint8_t mode, size_t *len)
{
    (void)mode;
    *len = 0;
    return NULL;
}

giii_err_t giii_usb_esp_hid_send(const uint8_t *report, size_t len)
{
    (void)report;
    (void)len;
    return GIII_ERR_UNSUPPORTED;
}

giii_err_t giii_usb_esp_midi_send(const uint8_t pkt[4])
{
    (void)pkt;
    return GIII_ERR_UNSUPPORTED;
}

giii_err_t giii_usb_esp_device(bool on)
{
    (void)on;
    return GIII_ERR_UNSUPPORTED;
}

#elif CONFIG_GIII_USB_TRANSPORT_TINYUSB

#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_private/usb_phy.h"
#include "tusb.h"

static usb_phy_handle_t s_phy;
static wl_handle_t s_wl = WL_INVALID_HANDLE;
static giii_usb_esp_media_t s_media;
static portMUX_TYPE s_media_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_exposed;
static bool media_snapshot(giii_usb_esp_media_t *media)
{
    portENTER_CRITICAL(&s_media_mux);
    *media = s_media;
    bool present = s_exposed;
    portEXIT_CRITICAL(&s_media_mux);
    return present;
}
static volatile bool s_ev_attach, s_ev_eject, s_ev_gone;
static uint8_t *s_sector; /* read-modify-write of a partial wear-levelling sector */
static char s_serial[13];

enum { ITF_CDC = 0, ITF_CDC_DATA, ITF_MSC, ITF_TOTAL };
#define CFG_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_MSC_DESC_LEN)
#define CFG_CTL_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_HID_DESC_LEN)
#define CFG_MIDI_LEN (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_MIDI_DESC_LEN)

/* What the port enumerates (#21). CHARGE: disconnected (no pull-up), nothing enumerated. */
static volatile uint8_t s_mode = GIII_USB_MODE_SYNC;
static volatile bool s_device_on;

/* bcdDevice differs per mode: a PC that caches descriptors sees a new device */
static tusb_desc_device_t k_dev = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = CONFIG_GIII_USB_VID,
    .idProduct = CONFIG_GIII_USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

static const uint8_t k_cfg[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CFG_LEN, 0x00, 500),
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, 0x81, 8, 0x02, 0x82, 64),
    TUD_MSC_DESCRIPTOR(ITF_MSC, 5, 0x03, 0x83, 64),
};

/* controller: CDC + one HID interface (gamepad and keyboard reports), 16 B every 1 ms */
static const uint8_t k_cfg_ctl[] = {
    TUD_CONFIG_DESCRIPTOR(1, 3, 0, CFG_CTL_LEN, 0x00, 500),
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, 0x81, 8, 0x02, 0x82, 64),
    TUD_HID_DESCRIPTOR(2, 6, HID_ITF_PROTOCOL_NONE, GIII_USB_HID_DESC_LEN, 0x83, 16, 1),
};

/* MIDI: CDC + audio control + MIDI streaming (one cable each way) */
static const uint8_t k_cfg_midi[] = {
    TUD_CONFIG_DESCRIPTOR(1, 4, 0, CFG_MIDI_LEN, 0x00, 500),
    TUD_CDC_DESCRIPTOR(ITF_CDC, 4, 0x81, 8, 0x02, 0x82, 64),
    TUD_MIDI_DESCRIPTOR(2, 7, 0x03, 0x83, 64),
};

const uint8_t *giii_usb_esp_config(uint8_t mode, size_t *len)
{
    switch (mode) {
    case GIII_USB_MODE_SYNC:
        *len = sizeof(k_cfg);
        return k_cfg;
    case GIII_USB_MODE_CONTROLLER:
        *len = sizeof(k_cfg_ctl);
        return k_cfg_ctl;
    case GIII_USB_MODE_MIDI:
        *len = sizeof(k_cfg_midi);
        return k_cfg_midi;
    default:
        *len = 0;
        return NULL;
    }
}

uint8_t const *tud_descriptor_device_cb(void)
{
    return (uint8_t const *)&k_dev;
}

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    size_t n;
    const uint8_t *c = giii_usb_esp_config(s_mode, &n);
    return c != NULL ? c : k_cfg;
}

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    size_t n;
    return giii_usb_hid_descriptor(&n);
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)instance;
    (void)report_id;
    (void)type;
    (void)buffer;
    (void)reqlen;
    return 0; /* reports go out on the interrupt endpoint only */
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t type,
                           uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance;
    (void)report_id;
    (void)type;
    (void)buffer;
    (void)bufsize; /* keyboard LEDs from the PC: not used */
}

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    static uint16_t desc[33];
    static const char *strs[] = {NULL,
                                 "GiiiCon",
                                 "GiiiCon CoreS3",
                                 s_serial,
                                 "GiiiCon companion",
                                 "GiiiCon import",
                                 "GiiiCon controller",
                                 "GiiiCon MIDI"};
    size_t n = 0;
    if (index == 0) {
        desc[1] = 0x0409;
        n = 1;
    } else if (index < sizeof(strs) / sizeof(strs[0])) {
        const char *s = strs[index];
        n = strlen(s);
        n = n > 32 ? 32 : n;
        for (size_t i = 0; i < n; i++) {
            desc[1 + i] = (uint8_t)s[i];
        }
    } else {
        return NULL;
    }
    desc[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
    return desc;
}

/* --- MSC: the import partition, present only while exported ------------------------------ */

void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor_id[8], uint8_t product_id[16],
                        uint8_t product_rev[4])
{
    (void)lun;
    memcpy(vendor_id, "GiiiCon ", 8);
    memcpy(product_id, "Import volume   ", 16);
    memcpy(product_rev, "1.0 ", 4);
}

bool tud_msc_test_unit_ready_cb(uint8_t lun)
{
    if (!s_exposed) {
        (void)tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0x00); /* medium not present */
        return false;
    }
    s_ev_attach = true;
    return true;
}

void tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count, uint16_t *block_size)
{
    (void)lun;
    giii_usb_esp_media_t media;
    (void)media_snapshot(&media);
    if (media.read != NULL) {
        *block_count = media.blocks;
        *block_size = media.block_size;
        return;
    }
    size_t sec = s_wl != WL_INVALID_HANDLE ? wl_sector_size(s_wl) : 4096;
    *block_size = (uint16_t)sec;
    *block_count = s_wl != WL_INVALID_HANDLE ? (uint32_t)(wl_size(s_wl) / sec) : 0;
}

bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition, bool start, bool load_eject)
{
    (void)lun;
    (void)power_condition;
    if (load_eject && !start && s_exposed) {
        s_exposed = false;
        s_ev_eject = true;
    }
    return true;
}

int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset, void *buffer,
                          uint32_t bufsize)
{
    (void)lun;
    giii_usb_esp_media_t media;
    if (!media_snapshot(&media)) {
        return -1;
    }
    if (media.read != NULL) {
        uint64_t addr = (uint64_t)lba * media.block_size + offset;
        uint64_t cap = (uint64_t)media.blocks * media.block_size;
        if (addr > cap || bufsize > cap - addr)
            return -1;
        return media.read(media.ctx, addr, buffer, bufsize) == GIII_OK ? (int32_t)bufsize : -1;
    }
    size_t addr = (size_t)lba * wl_sector_size(s_wl) + offset;
    return wl_read(s_wl, addr, buffer, bufsize) == ESP_OK ? (int32_t)bufsize : -1;
}

int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset, uint8_t *buffer,
                           uint32_t bufsize)
{
    (void)lun;
    giii_usb_esp_media_t media;
    if (!media_snapshot(&media)) {
        return -1;
    }
    if (media.read != NULL) {
        uint64_t addr = (uint64_t)lba * media.block_size + offset;
        uint64_t cap = (uint64_t)media.blocks * media.block_size;
        if (media.readonly || media.write == NULL || addr > cap || bufsize > cap - addr) {
            (void)tud_msc_set_sense(lun, SCSI_SENSE_DATA_PROTECT, 0x27, 0);
            return -1;
        }
        return media.write(media.ctx, addr, buffer, bufsize) == GIII_OK ? (int32_t)bufsize : -1;
    }
    size_t sec = wl_sector_size(s_wl);
    size_t base = (size_t)lba * sec;
    if (offset == 0 && bufsize == sec) {
        if (wl_erase_range(s_wl, base, sec) != ESP_OK ||
            wl_write(s_wl, base, buffer, sec) != ESP_OK) {
            return -1;
        }
        return (int32_t)bufsize;
    }
    if (s_sector == NULL || offset + bufsize > sec ||
        wl_read(s_wl, base, s_sector, sec) != ESP_OK) {
        return -1;
    }
    memcpy(s_sector + offset, buffer, bufsize);
    if (wl_erase_range(s_wl, base, sec) != ESP_OK ||
        wl_write(s_wl, base, s_sector, sec) != ESP_OK) {
        return -1;
    }
    return (int32_t)bufsize;
}

int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16], void *buffer, uint16_t bufsize)
{
    (void)buffer;
    (void)bufsize;
    if (scsi_cmd[0] == SCSI_CMD_PREVENT_ALLOW_MEDIUM_REMOVAL) {
        return 0;
    }
    (void)tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0x00);
    return -1;
}

void tud_umount_cb(void)
{
    if (s_exposed) {
        s_exposed = false;
        s_ev_gone = true;
    }
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    tud_umount_cb(); /* cable pulled or the PC went to sleep */
}

static void usb_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (s_device_on) {
            tud_task_ext(20, false); /* returns, so the stack can be taken down for host mode */
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

static TaskHandle_t s_task;

giii_err_t giii_usb_esp_start(void)
{
    usb_phy_config_t phy = {.controller = USB_PHY_CTRL_OTG,
                            .target = USB_PHY_TARGET_INT,
                            .otg_mode = USB_OTG_MODE_DEVICE};
    if (usb_new_phy(&phy, &s_phy) != ESP_OK) {
        return GIII_ERR_IO;
    }
    uint8_t mac[6] = {0};
    (void)esp_efuse_mac_get_default(mac);
    for (int i = 0; i < 6; i++) {
        static const char hex[] = "0123456789ABCDEF";
        s_serial[i * 2] = hex[mac[i] >> 4];
        s_serial[i * 2 + 1] = hex[mac[i] & 15];
    }
    if (!tusb_init()) {
        return GIII_ERR_IO;
    }
    s_device_on = true;
    if (s_task == NULL &&
        xTaskCreatePinnedToCore(usb_task, "giii.usb", 4096, NULL, 5, &s_task, 0) != pdPASS) {
        return GIII_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "companion protocol on USB OTG (CDC-ACM + MSC)");
    return GIII_OK;
}

size_t giii_usb_esp_read(uint8_t *buf, size_t cap)
{
    return s_device_on && tud_cdc_available() ? tud_cdc_read(buf, (uint32_t)cap) : 0;
}

giii_err_t giii_usb_esp_write(const uint8_t *data, size_t len)
{
    int64_t spins = 0;
    while (len > 0) {
        if (!s_device_on || !tud_cdc_connected()) {
            return GIII_ERR_UNAVAILABLE;
        }
        uint32_t n = tud_cdc_write(data, (uint32_t)len);
        (void)tud_cdc_write_flush();
        data += n;
        len -= n;
        if (n == 0) {
            if (++spins > 100) {
                return GIII_ERR_TIMEOUT; /* the PC stopped reading */
            }
            vTaskDelay(1);
        }
    }
    return GIII_OK;
}

bool giii_usb_esp_connected(void)
{
    return s_device_on && tud_cdc_connected();
}

bool giii_usb_esp_has_msc(void)
{
    return s_mode == GIII_USB_MODE_SYNC;
}

bool giii_usb_esp_otg(void)
{
    return true;
}

giii_err_t giii_usb_esp_set_mode(uint8_t mode)
{
    if (mode >= GIII_USB_MODE_HOST) {
        return GIII_ERR_INVALID_ARG; /* host mode: giii_usb_esp_device(false), then the host lib */
    }
    if (!s_device_on) {
        return GIII_ERR_STATE;
    }
    /* drop off the bus, change what we are, come back: the PC enumerates us again */
    (void)tud_disconnect();
    if (s_exposed) {
        s_exposed = false;
        s_ev_gone = true;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    s_mode = mode;
    k_dev.bcdDevice = (uint16_t)(0x0100 + mode);
    if (mode != GIII_USB_MODE_CHARGE && !tud_connect()) {
        return GIII_ERR_IO;
    }
    return GIII_OK;
}

giii_err_t giii_usb_esp_hid_send(const uint8_t *report, size_t len)
{
    if (s_mode != GIII_USB_MODE_CONTROLLER || len < 2 || len > 1 + CFG_TUD_HID_EP_BUFSIZE) {
        return GIII_ERR_STATE;
    }
    if (!tud_hid_ready()) {
        return GIII_ERR_AGAIN; /* the PC has not polled the last one yet */
    }
    return tud_hid_report(report[0], report + 1, (uint16_t)(len - 1)) ? GIII_OK : GIII_ERR_IO;
}

giii_err_t giii_usb_esp_midi_send(const uint8_t pkt[4])
{
    if (s_mode != GIII_USB_MODE_MIDI || !tud_midi_mounted()) {
        return GIII_ERR_STATE;
    }
    return tud_midi_packet_write(pkt) ? GIII_OK : GIII_ERR_AGAIN;
}

giii_err_t giii_usb_esp_device(bool on)
{
    if (on == s_device_on) {
        return GIII_OK;
    }
    if (!on) {
        (void)tud_disconnect();
        s_device_on = false;
        vTaskDelay(pdMS_TO_TICKS(60)); /* the task is out of tud_task_ext */
        (void)tud_deinit(0);
        if (s_phy != NULL) {
            (void)usb_del_phy(s_phy); /* the host library installs its own */
            s_phy = NULL;
        }
        return GIII_OK;
    }
    s_mode = GIII_USB_MODE_SYNC;
    k_dev.bcdDevice = 0x0100 + GIII_USB_MODE_SYNC;
    return giii_usb_esp_start();
}

bool giii_usb_esp_host_mounted(void)
{
    return s_device_on && tud_mounted();
}

giii_err_t giii_usb_esp_msc_attach(wl_handle_t wl)
{
    if (s_exposed)
        return GIII_ERR_BUSY;
    portENTER_CRITICAL(&s_media_mux);
    memset(&s_media, 0, sizeof(s_media));
    portEXIT_CRITICAL(&s_media_mux);
    s_wl = wl;
    if (s_sector == NULL) {
        s_sector = heap_caps_malloc(wl_sector_size(wl), MALLOC_CAP_DEFAULT);
    }
    return s_sector != NULL ? GIII_OK : GIII_ERR_NO_MEM;
}

giii_err_t giii_usb_esp_msc_expose(bool on)
{
    if (on && s_wl == WL_INVALID_HANDLE && s_media.read == NULL) {
        return GIII_ERR_STATE;
    }
    s_ev_attach = s_ev_eject = s_ev_gone = false;
    portENTER_CRITICAL(&s_media_mux);
    s_exposed = on;
    portEXIT_CRITICAL(&s_media_mux);
    return GIII_OK;
}

uint8_t giii_usb_esp_msc_event(void)
{
    if (s_ev_eject) {
        s_ev_eject = false;
        return GIII_MSC_HOST_EJECT;
    }
    if (s_ev_gone) {
        s_ev_gone = false;
        return GIII_MSC_HOST_GONE;
    }
    if (s_ev_attach) {
        s_ev_attach = false;
        return GIII_MSC_HOST_ATTACH;
    }
    return 0;
}

#else /* no transport */

giii_err_t giii_usb_esp_start(void)
{
    return GIII_ERR_UNSUPPORTED;
}
size_t giii_usb_esp_read(uint8_t *buf, size_t cap)
{
    (void)buf;
    (void)cap;
    return 0;
}
giii_err_t giii_usb_esp_write(const uint8_t *data, size_t len)
{
    (void)data;
    (void)len;
    return GIII_ERR_UNSUPPORTED;
}
bool giii_usb_esp_connected(void)
{
    return false;
}
bool giii_usb_esp_has_msc(void)
{
    return false;
}
bool giii_usb_esp_host_mounted(void)
{
    return false;
}
giii_err_t giii_usb_esp_msc_attach(wl_handle_t wl)
{
    (void)wl;
    return GIII_ERR_UNSUPPORTED;
}
giii_err_t giii_usb_esp_msc_expose(bool on)
{
    (void)on;
    return GIII_ERR_UNSUPPORTED;
}
uint8_t giii_usb_esp_msc_event(void)
{
    return 0;
}
bool giii_usb_esp_otg(void)
{
    return false;
}
giii_err_t giii_usb_esp_set_mode(uint8_t mode)
{
    return mode == GIII_USB_MODE_CHARGE ? GIII_OK : GIII_ERR_UNSUPPORTED;
}
const uint8_t *giii_usb_esp_config(uint8_t mode, size_t *len)
{
    (void)mode;
    *len = 0;
    return NULL;
}
giii_err_t giii_usb_esp_hid_send(const uint8_t *report, size_t len)
{
    (void)report;
    (void)len;
    return GIII_ERR_UNSUPPORTED;
}
giii_err_t giii_usb_esp_midi_send(const uint8_t pkt[4])
{
    (void)pkt;
    return GIII_ERR_UNSUPPORTED;
}
giii_err_t giii_usb_esp_device(bool on)
{
    (void)on;
    return GIII_ERR_UNSUPPORTED;
}

#endif

giii_err_t giii_usb_esp_msc_media(const giii_usb_esp_media_t *media)
{
#if CONFIG_GIII_USB_TRANSPORT_TINYUSB
    if (s_exposed)
        return GIII_ERR_BUSY;
    if (media != NULL && (media->read == NULL || media->blocks == 0 || media->block_size == 0))
        return GIII_ERR_INVALID_ARG;
    portENTER_CRITICAL(&s_media_mux);
    if (media == NULL)
        memset(&s_media, 0, sizeof(s_media));
    else
        s_media = *media;
    portEXIT_CRITICAL(&s_media_mux);
    return GIII_OK;
#else
    (void)media;
    return GIII_ERR_UNSUPPORTED;
#endif
}
