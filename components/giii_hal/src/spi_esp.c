#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_rom_gpio.h"
#include "giii/hal/spi.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_sig_map.h"

static bool initialized;
giii_err_t giii_hal_spi2_init(void)
{
    if (initialized)
        return GIII_OK;
    /* Deassert both devices even when panel startup failed or is disabled.
     * SD requires startup clocks with every other shared-bus CS high. */
    gpio_config_t cs = {.pin_bit_mask = (1ULL << 3) | (1ULL << 4), .mode = GPIO_MODE_OUTPUT};
    if (gpio_config(&cs) != ESP_OK || gpio_set_level(3, 1) != ESP_OK ||
        gpio_set_level(4, 1) != ESP_OK)
        return GIII_ERR_IO;
    spi_bus_config_t cfg = {.mosi_io_num = 37,
                            .miso_io_num = 35,
                            .sclk_io_num = 36,
                            .quadwp_io_num = -1,
                            .quadhd_io_num = -1,
                            .max_transfer_sz = 320 * 16 * 2};
    /* INVALID_STATE is an ownership violation, not somebody else's valid bus. */
    if (spi_bus_initialize(SPI2_HOST, &cfg, SPI_DMA_CH_AUTO) != ESP_OK)
        return GIII_ERR_IO;
    esp_rom_gpio_connect_out_signal(35, SIG_GPIO_OUT_IDX, false, false);
    gpio_ll_output_disable(&GPIO, 35);
    initialized = true;
    return GIII_OK;
}
void IRAM_ATTR giii_hal_spi2_lcd_dc(bool data)
{
    gpio_ll_set_level(&GPIO, 35, data);
    gpio_ll_output_enable(&GPIO, 35);
}
void IRAM_ATTR giii_hal_spi2_lcd_release(void)
{
    gpio_ll_output_disable(&GPIO, 35);
}
