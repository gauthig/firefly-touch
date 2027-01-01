/*
 * hub_can -- the services hub on the RV-C bus (#142 stage 1, issue #152).
 *
 * Source address CONFIG_FIREFLY_HUB_SOURCE_ADDR (0x86, index 6 in
 * panels/REGISTRY.md). Built from gateway/main/gw_can.c (near-copy rule: each
 * node keeps its own copy). The hub hears what a wired panel hears -- light
 * status, tanks and the gateway's 0FFC0-0FFCF block -- so it can later serve
 * the phone app without asking the gateway for anything.
 *
 *   can_rx (prio 12): tables; notes any other node using our address
 *   can_tx (prio 11): drains the TX queue; bus-off recovery every second
 *
 * Quiet start (#134): nothing is ever sent until the G6 has been heard.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#include "rvc_protocol.h"

esp_err_t hub_can_start(void);

/* True while the G6's frames are arriving (5 s). */
bool hub_can_g6_alive(void);

/* Queues one DC_DIMMER_COMMAND_2, exactly as the panels send it. Never blocks;
 * false before the G6 is heard or if the queue is full. */
bool hub_can_send_dimmer(uint8_t instance, rvc_dimmer_cmd_t cmd, uint8_t level);

/* Queues one frame of our own DGN block (the thermostat's 0FFCA from the phone).
 * Same rules as hub_can_send_dimmer. */
bool hub_can_send_dgn(uint32_t dgn, const uint8_t data[8]);

/* True while the gateway's heartbeat (0FFCF) is arriving (15 s). */
bool hub_can_gateway_alive(void);

/* What the phone link hears (#154). Called from the receive task: keep it short.
 *   HUB_CAN_LIGHT: a dimmer status that changed; key = instance, data[0] level, data[1] on
 *   HUB_CAN_TANK:  a TANK_STATUS whose bytes changed; data = the 8 bytes
 *   HUB_CAN_DGN:   every frame of 0FFC0-0FFCF; key = low byte of the DGN */
typedef enum { HUB_CAN_LIGHT, HUB_CAN_TANK, HUB_CAN_DGN } hub_can_kind_t;
typedef void (*hub_can_listener_t)(hub_can_kind_t kind, uint8_t key, const uint8_t data[8]);
void hub_can_set_listener(hub_can_listener_t fn);
/* Calls fn once for everything held now: lights, tanks, the last of each DGN. */
void hub_can_snapshot(hub_can_listener_t fn);

/* One log summary: controller state, counters, lights, tanks, our DGN block. */
void hub_can_report(void);
