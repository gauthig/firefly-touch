/*
 * dgn_rx -- a CAN panel's consumer of the gateway's custom DGNs (#98 step B).
 * Only built into a PANEL_DGN_RX panel. twai_rx_task hands every frame in
 * 0FFC0-0FFCF to dgn_rx_enqueue() (never blocks); a task drains them through
 * dgn_convert.c into the same UI entry points the ESP-NOW telemetry used.
 */
#pragma once

#include <stdint.h>

#include "esp_err.h"

esp_err_t dgn_rx_start(void);

/* Non-blocking; drops (and counts) the frame if the queue is full. Safe to
 * call before dgn_rx_start() -- the frame is dropped. */
void dgn_rx_enqueue(uint32_t dgn, const uint8_t *data, uint8_t dlc);
