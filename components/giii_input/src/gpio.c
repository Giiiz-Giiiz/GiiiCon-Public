#include <stdio.h>
#include <string.h>

#include "giii/input/adapters.h"

giii_err_t giii_gpio_input_init(giii_gpio_input_t *g, giii_input_router_t *r, const char *name,
                                const giii_gpio_map_t *map, uint8_t n, uint16_t debounce_ms)
{
    if (g == NULL || r == NULL || map == NULL || n == 0 || n > GIII_GPIO_INPUT_MAX ||
        debounce_ms > 100) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(g, 0, sizeof(*g));
    giii_input_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.cls = GIII_DEV_GPIO;
    (void)snprintf(caps.name, sizeof(caps.name), "%s", name != NULL ? name : "buttons");
    for (uint8_t i = 0; i < n; i++) {
        if (map[i].bit > 31 || !giii_input_code_valid(map[i].code) ||
            map[i].code > GIII_BTN_GAMEPAD_LAST) {
            return GIII_ERR_INVALID_ARG;
        }
        caps.buttons |= 1u << map[i].code;
    }
    g->router = r;
    g->n = n;
    memcpy(g->map, map, sizeof(map[0]) * n);
    g->debounce_us = (int64_t)debounce_ms * 1000;
    return giii_input_connect(r, &caps, &g->dev);
}

void giii_gpio_input_sample(giii_gpio_input_t *g, uint32_t pressed, int64_t t_us)
{
    if (g->dev == 0) {
        return;
    }
    for (uint8_t i = 0; i < g->n; i++) {
        uint32_t bit = 1u << g->map[i].bit;
        bool raw = (pressed & bit) != 0;
        bool cur = (g->stable & bit) != 0;
        if (raw == cur) {
            g->candidate &= ~bit; /* bounced back: start over next time */
            continue;
        }
        if (!(g->candidate & bit)) {
            g->candidate |= bit;
            g->since_us[g->map[i].bit] = t_us;
        }
        if (t_us - g->since_us[g->map[i].bit] >= g->debounce_us) {
            g->candidate &= ~bit;
            g->stable ^= bit;
            giii_input_button(g->router, g->dev, g->map[i].code, raw, t_us);
            if (g->map[i].code == g->hold_code && g->hold_code != 0) {
                if (raw) {
                    g->hold_down_us = t_us;
                    g->hold_fired = false;
                } else if (g->hold_fired) {
                    g->hold_fired = false;
                    giii_input_button(g->router, g->dev, GIII_BTN_HOME, false, t_us);
                }
            }
        }
    }
    if (g->hold_code != 0 && !g->hold_fired) {
        for (uint8_t i = 0; i < g->n; i++) {
            if (g->map[i].code == g->hold_code && (g->stable & (1u << g->map[i].bit)) != 0 &&
                t_us - g->hold_down_us >= g->hold_us) {
                /* Timed from the press, so the emergency hold counts from there too. */
                g->hold_fired = true;
                giii_input_button(g->router, g->dev, GIII_BTN_HOME, true, g->hold_down_us);
                break;
            }
        }
    }
}

giii_err_t giii_gpio_input_hold_home(giii_gpio_input_t *g, uint16_t code, uint16_t hold_ms)
{
    if (g == NULL) {
        return GIII_ERR_INVALID_ARG;
    }
    if (code == 0) {
        if (g->hold_fired && g->dev != 0) {
            giii_input_button(g->router, g->dev, GIII_BTN_HOME, false, g->hold_down_us);
        }
        g->hold_code = 0;
        g->hold_fired = false;
        return GIII_OK;
    }
    bool mapped = false;
    for (uint8_t i = 0; i < g->n; i++) {
        mapped = mapped || g->map[i].code == code;
    }
    if (!mapped || code == GIII_BTN_HOME || hold_ms < 100 || hold_ms > 5000) {
        return GIII_ERR_INVALID_ARG;
    }
    g->hold_code = code;
    g->hold_us = (int64_t)hold_ms * 1000;
    g->hold_fired = false;
    return GIII_OK;
}

void giii_gpio_input_close(giii_gpio_input_t *g)
{
    if (g->dev != 0 && g->hold_fired) {
        /* do not leave the router's HOME held when the board goes away */
        g->hold_fired = false;
        giii_input_button(g->router, g->dev, GIII_BTN_HOME, false, g->hold_down_us);
    }
    if (g->dev != 0) {
        giii_input_disconnect(g->router, g->dev);
        g->dev = 0;
    }
}
