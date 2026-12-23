/* The simulator's OS slots (#28): the real update core on two RAM slots, trusting the
 * development OS key, with a simulated restart and health check after an update. */
#pragma once

#include "giii/usb/server.h"

void os_sim_init(giii_usb_server_config_t *cfg);
void os_sim_devinfo(giii_usb_devinfo_t *d);
