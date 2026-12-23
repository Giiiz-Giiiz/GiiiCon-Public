/*
 * ILI9342C / ILI9342E panel on the CoreS3 Lite's SPI2 (device only; see ADR-003).
 *
 * UNVERIFIED ON HARDWARE. Init sequences and the C/E identification follow
 * M5GFX 0.2.32 (Panel_ILI9342.hpp and _probe_ili9342_variant, MIT; values only).
 * GPIO35 is both microSD MISO and LCD D/C: the driver drives it as D/C only while
 * the LCD's chip select is active and releases it afterwards.
 */
#pragma once

#include "giii/gfx/compositor.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_ILI9342_AUTO = 0,
    GIII_ILI9342_C = 1,
    GIII_ILI9342_E = 2,
} giii_ili9342_variant_t;

typedef struct {
    giii_display_t disp;
    void *spi;     /* spi_device_handle_t */
    uint16_t *dma; /* internal, DMA-capable bounce buffer */
    size_t dma_pixels;
    giii_ili9342_variant_t variant;
    uint32_t keys[4]; /* raw identification read-backs, for the hardware-test log */
} giii_ili9342_t;

/* `reset` toggles LCD_RST through the IO expander (HAL); may be NULL. */
giii_err_t giii_ili9342_init(giii_ili9342_t *p, giii_ili9342_variant_t want,
                             void (*reset)(void *ctx, bool level), void *reset_ctx);

#ifdef __cplusplus
}
#endif
