/*
 * gw_publish — the v2 DGNs (0FFC0-0FFCF) from the gateway's BLE readings.
 * See gw_publish.c and docs/RVC-CUSTOM-DGNS.md.
 */
#pragma once

#include "esp_err.h"

/* The gateway's own firmware version, carried in the 0FFCF heartbeat. The
 * major follows main/firefly_version.h's global FIREFLY_VERSION_MAJOR. */
#define GW_FW_MAJOR 2u
#define GW_FW_MINOR 13u   /* 2.11: recovers from stuck ESP-NOW sends (#145); 2.12: update answers held, encrypted update pieces, health-based confirm, at most 3 stuck restarts an hour (#140 review); 2.13: reports a rollback at once after the restart (#140) */

/* Starts the 1 s publishing task. Needs gw_can_start() in normal mode. */
esp_err_t gw_publish_start(void);

/* One log line of frames sent per DGN. */
void gw_publish_report(void);
