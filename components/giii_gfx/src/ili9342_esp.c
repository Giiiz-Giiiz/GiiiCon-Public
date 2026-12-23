#include <string.h>

#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_rom_gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "giii/gfx/ili9342.h"
#include "giii/hal/spi.h"

#define PIN_SCLK 36
#define PIN_MOSI 37
#define PIN_MISO_DC 35
#define PIN_CS 3
#define WRITE_HZ 40000000
#define BAND_PIXELS (320 * 16)

/* transaction user field: bit0 = D/C level */
static void IRAM_ATTR pre_cb(spi_transaction_t *t)
{
    giii_hal_spi2_lcd_dc(((uint32_t)(uintptr_t)t->user & 1) != 0);
}

static void IRAM_ATTR post_cb(spi_transaction_t *t)
{
    (void)t;
    giii_hal_spi2_lcd_release();
}

static giii_err_t tx(giii_ili9342_t *p, bool data, const void *buf, size_t len)
{
    if (len == 0) {
        return GIII_OK;
    }
    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = buf,
        .user = (void *)(uintptr_t)(data ? 1 : 0),
    };
    if (len <= 4) {
        t.flags = SPI_TRANS_USE_TXDATA;
        t.tx_buffer = NULL;
        memcpy(t.tx_data, buf, len);
    }
    return spi_device_polling_transmit(p->spi, &t) == ESP_OK ? GIII_OK : GIII_ERR_IO;
}

static giii_err_t cmd(giii_ili9342_t *p, uint8_t c, const uint8_t *args, size_t n)
{
    giii_err_t err = tx(p, false, &c, 1);
    return err == GIII_OK ? tx(p, true, args, n) : err;
}

/* Command, then read one byte after one dummy bit over the bidirectional SDA line. The
 * command goes in the command phase: the ESP32-S3 half-duplex master cannot have both a
 * MOSI and a MISO data phase in one transaction (seen on device). */
static uint8_t read8(giii_ili9342_t *p, uint8_t c)
{
    spi_transaction_ext_t t = {
        .base = {.flags = SPI_TRANS_USE_RXDATA | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR |
                          SPI_TRANS_VARIABLE_DUMMY,
                 .cmd = c,
                 .length = 0,
                 .rxlength = 8,
                 .user = (void *)(uintptr_t)0},
        .command_bits = 8,
        .address_bits = 0,
        .dummy_bits = 1,
    };
    if (spi_device_polling_transmit(p->spi, &t.base) != ESP_OK) {
        return 0;
    }
    return t.base.rx_data[0];
}

static uint8_t read_param(giii_ili9342_t *p, uint8_t c, uint8_t index)
{
    uint8_t sel = (uint8_t)(0x10 | index);
    cmd(p, 0xD9, &sel, 1);
    return read8(p, c) & 0x7F; /* normalised like M5GFX: one dummy bit shifts the byte */
}

static giii_ili9342_variant_t identify(giii_ili9342_t *p)
{
    static const uint8_t zero = 0x00, one = 0x01, cb = 0x1C;
    cmd(p, 0xD9, &zero, 1);
    cmd(p, 0xDD, &one, 1);
    cmd(p, 0xCB, &cb, 1);
    p->keys[0] = read_param(p, 0xDD, 1);
    p->keys[1] = read_param(p, 0xCB, 1);
    cmd(p, 0xD9, &zero, 1);
    if (p->keys[0] == 0x01 && p->keys[1] == 0x1C) {
        return GIII_ILI9342_E;
    }
    static const uint8_t extc[] = {0xFF, 0x93, 0x42};
    cmd(p, 0xC8, extc, sizeof(extc));
    p->keys[2] = read_param(p, 0xD3, 2);
    p->keys[3] = read_param(p, 0xD3, 3);
    cmd(p, 0xD9, &zero, 1);
    return (p->keys[2] == (0x93 & 0x7F) && p->keys[3] == 0x42) ? GIII_ILI9342_C : GIII_ILI9342_AUTO;
}

/* {cmd, n, args...}, 0xFF terminates; 0x80 in n = wait 120 ms afterwards. */
static const uint8_t INIT_C[] = {
    0xC8, 3,    0xFF, 0x93, 0x42, 0xC0, 2,    0x12, 0x12, 0xC1, 1,    0x03, 0xC5, 1,
    0xF2, 0xB0, 1,    0xE0, 0xF6, 3,    0x01, 0x00, 0x00, 0xE0, 15,   0x00, 0x0C, 0x11,
    0x04, 0x11, 0x08, 0x37, 0x89, 0x4C, 0x06, 0x0C, 0x0A, 0x2E, 0x34, 0x0F, 0xE1, 15,
    0x00, 0x0B, 0x11, 0x05, 0x13, 0x09, 0x33, 0x67, 0x48, 0x07, 0x0E, 0x0B, 0x2E, 0x33,
    0x0F, 0xB6, 4,    0x08, 0x82, 0x1D, 0x04, 0x38, 0,    0x29, 0,    0x11, 0x80, 0xFF,
};
static const uint8_t INIT_E[] = {
    0xDD, 1,    0x01, 0xD5, 1,    0x00, 0xB1, 1,    0x22, 0xC8, 1,    0x38, 0xCB, 1,
    0x1C, 0xC9, 1,    0x1A, 0xCA, 1,    0x1A, 0xB7, 4,    0x5A, 0x41, 0x11, 0x19, 0xE4,
    15,   0x04, 0x08, 0x11, 0x06, 0x12, 0x07, 0x3A, 0x76, 0x47, 0x07, 0x0F, 0x0A, 0x11,
    0x19, 0x05, 0xE5, 15,   0x02, 0x03, 0x07, 0x06, 0x12, 0x07, 0x36, 0x5F, 0x48, 0x06,
    0x10, 0x0C, 0x16, 0x14, 0x09, 0x38, 0,    0x29, 0,    0x11, 0x80, 0xFF,
};

static giii_err_t run(giii_ili9342_t *p, const uint8_t *seq)
{
    while (*seq != 0xFF) {
        uint8_t c = seq[0];
        uint8_t n = seq[1] & 0x7F;
        giii_err_t err = cmd(p, c, seq + 2, n);
        if (err != GIII_OK) {
            return err;
        }
        if (seq[1] & 0x80) {
            vTaskDelay(pdMS_TO_TICKS(120));
        }
        seq += 2 + n;
    }
    return GIII_OK;
}

static giii_err_t set_window(giii_ili9342_t *p, giii_rect_t r)
{
    uint8_t ca[4] = {(uint8_t)(r.x >> 8), (uint8_t)r.x, (uint8_t)((r.x + r.w - 1) >> 8),
                     (uint8_t)(r.x + r.w - 1)};
    uint8_t ra[4] = {(uint8_t)(r.y >> 8), (uint8_t)r.y, (uint8_t)((r.y + r.h - 1) >> 8),
                     (uint8_t)(r.y + r.h - 1)};
    giii_err_t err = cmd(p, 0x2A, ca, 4);
    if (err == GIII_OK) {
        err = cmd(p, 0x2B, ra, 4);
    }
    if (err == GIII_OK) {
        uint8_t c = 0x2C;
        err = tx(p, false, &c, 1);
    }
    return err;
}

static giii_err_t flush(void *ctx, giii_rect_t r, const uint16_t *px)
{
    giii_ili9342_t *p = ctx;
    /* IDF 5.5 requires portMAX_DELAY for this API. SD commands themselves
     * have bounded deadlines; the lease groups window setup and its pixels. */
    if (spi_device_acquire_bus(p->spi, portMAX_DELAY) != ESP_OK) {
        return GIII_ERR_IO;
    }
    giii_err_t err = set_window(p, r);
    size_t total = (size_t)r.w * (size_t)r.h;
    while (err == GIII_OK && total > 0) {
        size_t n = total < p->dma_pixels ? total : p->dma_pixels;
        for (size_t i = 0; i < n; i++) {
            p->dma[i] = (uint16_t)((px[i] >> 8) | (px[i] << 8)); /* panel is big-endian */
        }
        err = tx(p, true, p->dma, n * 2);
        px += n;
        total -= n;
    }
    spi_device_release_bus(p->spi);
    return err;
}

giii_err_t giii_ili9342_init(giii_ili9342_t *p, giii_ili9342_variant_t want,
                             void (*reset)(void *ctx, bool level), void *reset_ctx)
{
    memset(p, 0, sizeof(*p));
    p->dma_pixels = BAND_PIXELS;
    p->dma = heap_caps_malloc(p->dma_pixels * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (p->dma == NULL) {
        return GIII_ERR_NO_MEM;
    }
    if (giii_hal_spi2_init() != GIII_OK) {
        heap_caps_free(p->dma);
        p->dma = NULL;
        return GIII_ERR_IO;
    }
    spi_device_interface_config_t dev = {
        .clock_speed_hz = WRITE_HZ,
        .mode = 0,
        .spics_io_num = PIN_CS,
        .queue_size = 4,
        .flags = SPI_DEVICE_3WIRE | SPI_DEVICE_HALFDUPLEX,
        .pre_cb = pre_cb,
        .post_cb = post_cb,
    };
    if (spi_bus_add_device(SPI2_HOST, &dev, (spi_device_handle_t *)&p->spi) != ESP_OK) {
        heap_caps_free(p->dma);
        p->dma = NULL;
        return GIII_ERR_IO;
    }
    if (reset != NULL) {
        reset(reset_ctx, false);
        vTaskDelay(pdMS_TO_TICKS(2));
        reset(reset_ctx, true);
        vTaskDelay(pdMS_TO_TICKS(120)); /* E reloads its registers for up to 120 ms */
    }
    p->variant = want != GIII_ILI9342_AUTO ? want : identify(p);
    if (p->variant == GIII_ILI9342_AUTO) {
        p->variant = GIII_ILI9342_C; /* neither key answered: M5GFX falls back to the C too */
    }
    giii_err_t err = run(p, p->variant == GIII_ILI9342_E ? INIT_E : INIT_C);
    static const uint8_t colmod = 0x55, madctl = 0xC8; /* MY|MX: upside down */
    if (err == GIII_OK) {
        err = cmd(p, 0x3A, &colmod, 1); /* RGB565 */
    }
    if (err == GIII_OK) {
        err = cmd(p, 0x36, &madctl, 1); /* CoreS3 landscape rotated 180, BGR */
    }
    if (err == GIII_OK) {
        err = cmd(p, 0x21, NULL, 0); /* inversion on (panel is inverted) */
    }
    p->disp = (giii_display_t){.w = 320, .h = 240, .flush = flush, .ctx = p};
    return err;
}
