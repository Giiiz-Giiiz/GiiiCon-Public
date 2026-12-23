/* HAL owns SPI2; LCD and SDSPI share spi_master's device bus lock. */
#pragma once
#include "giii/err.h"
#include <stdbool.h>
#ifdef ESP_PLATFORM
giii_err_t giii_hal_spi2_init(void);
/* LCD transaction callbacks only: called while spi_master owns the bus. */
void giii_hal_spi2_lcd_dc(bool data);
void giii_hal_spi2_lcd_release(void);
#endif
