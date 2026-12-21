/*
 * gw_valve -- the dump valves' path through the gateway (#124): valve commands
 * from CAN (0FFCE) to the valve node by signed radio, positions back onto CAN
 * (0FFCD) and to the wireless panels.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

/* Needs gw_can and espnow_link running. */
esp_err_t gw_valve_start(void);

/* The valve node has reported in the last 45 s. */
bool gw_valve_node_fresh(void);

void gw_valve_report(void);
