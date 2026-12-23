/* USB host: one external HID device (#21). Not verified on hardware. */
#include "sdkconfig.h"

#include <string.h>

#include "giii/usb/host_esp.h"

#if CONFIG_GIII_USB_TRANSPORT_TINYUSB

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/usb_host.h"

static const char *TAG = "giii.usbh";

static QueueHandle_t s_q;
static SemaphoreHandle_t s_lib_done, s_client_done;
static volatile bool s_stop;
static volatile int s_answer; /* 0 waiting, 1 accept, -1 refuse */
static volatile bool s_power_off;
static usb_host_client_handle_t s_client;
static usb_device_handle_t s_dev;
static volatile uint8_t s_new_addr;
static volatile bool s_gone;
static usb_transfer_t *s_ctrl, *s_in;
static volatile bool s_ctrl_done;
static uint8_t s_iface, s_ep_in;
static uint16_t s_mps;
static bool s_claimed;
static uint8_t s_rdesc[GIII_USBH_RDESC_MAX];
static size_t s_rdesc_len;

static void post(const giii_usbh_event_t *ev)
{
    if (s_q != NULL) {
        (void)xQueueSend(s_q, ev, 0); /* a full queue drops reports, never blocks the stack */
    }
}

static void post_error(const char *why)
{
    giii_usbh_event_t ev = {.kind = GIII_USBH_ERROR};
    size_t n = strlen(why);
    n = n < sizeof(ev.data) - 1 ? n : sizeof(ev.data) - 1;
    memcpy(ev.data, why, n);
    ev.len = (uint16_t)n;
    post(&ev);
}

static void client_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        s_new_addr = msg->new_dev.address;
    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        s_gone = true;
    }
}

static void ctrl_cb(usb_transfer_t *t)
{
    (void)t;
    s_ctrl_done = true;
}

static void in_cb(usb_transfer_t *t)
{
    if (t->status == USB_TRANSFER_STATUS_COMPLETED && t->actual_num_bytes > 0) {
        giii_usbh_event_t ev = {.kind = GIII_USBH_REPORT};
        size_t n = (size_t)t->actual_num_bytes;
        n = n < sizeof(ev.data) ? n : sizeof(ev.data);
        memcpy(ev.data, t->data_buffer, n);
        ev.len = (uint16_t)n;
        post(&ev);
    }
    if (!s_stop && !s_gone && s_claimed && t->status != USB_TRANSFER_STATUS_NO_DEVICE &&
        t->status != USB_TRANSFER_STATUS_CANCELED) {
        (void)usb_host_transfer_submit(t);
    }
}

/* A control IN transfer, waiting for it while still handling client events. */
static esp_err_t control_in(uint8_t req_type, uint8_t req, uint16_t value, uint16_t index,
                            uint16_t len, int *got)
{
    usb_setup_packet_t *setup = (usb_setup_packet_t *)s_ctrl->data_buffer;
    setup->bmRequestType = req_type;
    setup->bRequest = req;
    setup->wValue = value;
    setup->wIndex = index;
    setup->wLength = len;
    s_ctrl->num_bytes = (int)(sizeof(usb_setup_packet_t) + len);
    s_ctrl->device_handle = s_dev;
    s_ctrl->bEndpointAddress = 0;
    s_ctrl->callback = ctrl_cb;
    s_ctrl_done = false;
    esp_err_t e = usb_host_transfer_submit_control(s_client, s_ctrl);
    for (int i = 0; e == ESP_OK && !s_ctrl_done && i < 100; i++) {
        (void)usb_host_client_handle_events(s_client, pdMS_TO_TICKS(10));
    }
    if (e != ESP_OK || !s_ctrl_done || s_ctrl->status != USB_TRANSFER_STATUS_COMPLETED) {
        return ESP_FAIL;
    }
    *got = s_ctrl->actual_num_bytes - (int)sizeof(usb_setup_packet_t);
    return ESP_OK;
}

/* The interface the OS would drive: HID first, then anything else (to name it). */
static void pick_interface(const usb_config_desc_t *cfg, giii_usbh_event_t *ev)
{
    const uint8_t *p = (const uint8_t *)cfg;
    size_t total = cfg->wTotalLength;
    uint8_t cur_cls = 0, cur_if = 0, first_cls = 0;
    bool hid = false;
    s_iface = 0xFF;
    for (size_t i = 0; i + 2 <= total && p[i] >= 2 && i + p[i] <= total; i += p[i]) {
        if (p[i + 1] == USB_B_DESCRIPTOR_TYPE_INTERFACE && p[i] >= 9) {
            cur_if = p[i + 2];
            cur_cls = p[i + 5];
            first_cls = first_cls ? first_cls : cur_cls;
            if (cur_cls == 0x03 && !hid) {
                s_iface = cur_if;
            }
        } else if (p[i + 1] == USB_B_DESCRIPTOR_TYPE_ENDPOINT && p[i] >= 7 && cur_cls == 0x03 &&
                   !hid && cur_if == s_iface && (p[i + 2] & 0x80) && (p[i + 3] & 3) == 3) {
            s_ep_in = p[i + 2];
            s_mps = (uint16_t)((p[i + 4] | p[i + 5] << 8) & 0x7FF);
            hid = true;
        }
    }
    ev->cls = hid ? 0x03 : first_cls;
    ev->max_ma = (uint16_t)(cfg->bMaxPower * 2);
}

static void open_device(uint8_t addr)
{
    giii_usbh_event_t ev = {.kind = GIII_USBH_ATTACH};
    const usb_device_desc_t *dd = NULL;
    const usb_config_desc_t *cfg = NULL;
    s_ep_in = 0;
    s_rdesc_len = 0;
    if (usb_host_device_open(s_client, addr, &s_dev) != ESP_OK ||
        usb_host_get_device_descriptor(s_dev, &dd) != ESP_OK ||
        usb_host_get_active_config_descriptor(s_dev, &cfg) != ESP_OK) {
        post_error("the device did not enumerate");
        return;
    }
    ev.vid = dd->idVendor;
    ev.pid = dd->idProduct;
    pick_interface(cfg, &ev);
    if (ev.cls == 0x03 && s_ep_in != 0) {
        int got = 0;
        /* GET_DESCRIPTOR(Report) to the interface */
        if (control_in(0x81, 0x06, 0x2200, s_iface, sizeof(s_rdesc), &got) == ESP_OK && got > 0) {
            s_rdesc_len = (size_t)got;
            memcpy(s_rdesc, s_ctrl->data_buffer + sizeof(usb_setup_packet_t), s_rdesc_len);
        }
    }
    s_answer = 0;
    post(&ev);
}

static void start_reports(void)
{
    if (s_dev == NULL || s_ep_in == 0 || s_rdesc_len == 0) {
        return;
    }
    if (usb_host_interface_claim(s_client, s_dev, s_iface, 0) != ESP_OK) {
        post_error("the HID interface could not be claimed");
        return;
    }
    s_claimed = true;
    if (s_in == NULL && usb_host_transfer_alloc(64, 0, &s_in) != ESP_OK) {
        post_error("no memory for HID transfers");
        return;
    }
    s_in->device_handle = s_dev;
    s_in->bEndpointAddress = s_ep_in;
    s_in->num_bytes = s_mps > 0 && s_mps <= 64 ? s_mps : 8;
    s_in->callback = in_cb;
    if (usb_host_transfer_submit(s_in) != ESP_OK) {
        post_error("the HID endpoint did not start");
    }
}

static void close_device(void)
{
    if (s_dev == NULL) {
        return;
    }
    if (s_claimed) {
        (void)usb_host_endpoint_halt(s_dev, s_ep_in);
        (void)usb_host_endpoint_flush(s_dev, s_ep_in);
        (void)usb_host_endpoint_clear(s_dev, s_ep_in);
        (void)usb_host_interface_release(s_client, s_dev, s_iface);
        s_claimed = false;
    }
    (void)usb_host_device_close(s_client, s_dev);
    s_dev = NULL;
}

static void client_task(void *arg)
{
    (void)arg;
    usb_host_client_config_t cc = {.is_synchronous = false,
                                   .max_num_event_msg = 5,
                                   .async = {.client_event_callback = client_cb}};
    if (usb_host_client_register(&cc, &s_client) != ESP_OK ||
        usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + GIII_USBH_RDESC_MAX, 0, &s_ctrl) !=
            ESP_OK) {
        post_error("the USB host client did not start");
        xSemaphoreGive(s_client_done);
        vTaskDelete(NULL);
        return;
    }
    while (!s_stop) {
        (void)usb_host_client_handle_events(s_client, pdMS_TO_TICKS(20));
        if (s_new_addr != 0 && s_dev == NULL) {
            uint8_t a = s_new_addr;
            s_new_addr = 0;
            open_device(a);
        }
        if (s_answer == 1) {
            s_answer = 2;
            start_reports();
        } else if (s_answer == -1) {
            s_answer = 2;
            if (s_power_off) {
                (void)usb_host_lib_set_root_port_power(false); /* over the power budget */
            }
        }
        if (s_gone) {
            s_gone = false;
            close_device();
            giii_usbh_event_t ev = {.kind = GIII_USBH_GONE};
            post(&ev);
        }
    }
    close_device();
    if (s_in != NULL) {
        (void)usb_host_transfer_free(s_in);
        s_in = NULL;
    }
    (void)usb_host_transfer_free(s_ctrl);
    s_ctrl = NULL;
    (void)usb_host_client_deregister(s_client);
    s_client = NULL;
    xSemaphoreGive(s_client_done);
    vTaskDelete(NULL);
}

static void lib_task(void *arg)
{
    (void)arg;
    bool clients_gone = false;
    for (;;) {
        uint32_t flags = 0;
        (void)usb_host_lib_handle_events(pdMS_TO_TICKS(50), &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            clients_gone = true;
            (void)usb_host_device_free_all();
        }
        if (s_stop && clients_gone &&
            (flags & USB_HOST_LIB_EVENT_FLAGS_ALL_FREE || usb_host_device_free_all() == ESP_OK)) {
            break;
        }
    }
    (void)usb_host_uninstall();
    xSemaphoreGive(s_lib_done);
    vTaskDelete(NULL);
}

giii_err_t giii_usbh_start(void)
{
    if (s_q == NULL) {
        s_q = xQueueCreate(16, sizeof(giii_usbh_event_t));
        s_lib_done = xSemaphoreCreateBinary();
        s_client_done = xSemaphoreCreateBinary();
        if (s_q == NULL || s_lib_done == NULL || s_client_done == NULL) {
            return GIII_ERR_NO_MEM;
        }
    }
    xQueueReset(s_q);
    s_stop = false;
    s_gone = false;
    s_new_addr = 0;
    usb_host_config_t hc = {.skip_phy_setup = false, .intr_flags = 0};
    if (usb_host_install(&hc) != ESP_OK) {
        return GIII_ERR_IO;
    }
    if (xTaskCreatePinnedToCore(lib_task, "giii.usbh", 4096, NULL, 5, NULL, 0) != pdPASS ||
        xTaskCreatePinnedToCore(client_task, "giii.usbhc", 4096, NULL, 5, NULL, 0) != pdPASS) {
        return GIII_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "USB host on the OTG port");
    return GIII_OK;
}

void giii_usbh_stop(void)
{
    if (s_q == NULL) {
        return;
    }
    s_stop = true;
    (void)usb_host_lib_unblock();
    (void)xSemaphoreTake(s_client_done, pdMS_TO_TICKS(1000));
    (void)xSemaphoreTake(s_lib_done, pdMS_TO_TICKS(1000));
}

bool giii_usbh_poll(giii_usbh_event_t *ev)
{
    return s_q != NULL && xQueueReceive(s_q, ev, 0) == pdTRUE;
}

const uint8_t *giii_usbh_report_desc(size_t *len)
{
    *len = s_rdesc_len;
    return s_rdesc;
}

void giii_usbh_accept(bool ok, bool power_off)
{
    s_power_off = power_off;
    s_answer = ok ? 1 : -1;
}

#else /* the PHY belongs to USB-Serial/JTAG */

giii_err_t giii_usbh_start(void)
{
    return GIII_ERR_UNSUPPORTED;
}
void giii_usbh_stop(void)
{
}
bool giii_usbh_poll(giii_usbh_event_t *ev)
{
    (void)ev;
    return false;
}
const uint8_t *giii_usbh_report_desc(size_t *len)
{
    *len = 0;
    return NULL;
}
void giii_usbh_accept(bool ok, bool power_off)
{
    (void)ok;
    (void)power_off;
}

#endif
