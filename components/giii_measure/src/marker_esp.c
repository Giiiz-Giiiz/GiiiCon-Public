#include "giii/measure.h"

#if defined(CONFIG_GIII_MEASURE_GPIO_MARKER)
#include "driver/gpio.h"

void giii_measure_marker(bool level)
{
    static bool configured;
    if (!configured) {
        gpio_reset_pin(CONFIG_GIII_MEASURE_GPIO_MARKER_PIN);
        gpio_set_direction(CONFIG_GIII_MEASURE_GPIO_MARKER_PIN, GPIO_MODE_OUTPUT);
        configured = true;
    }
    gpio_set_level(CONFIG_GIII_MEASURE_GPIO_MARKER_PIN, level ? 1 : 0);
}
#endif
