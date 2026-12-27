/*
 * gw_can — the gateway's RV-C bus I/O (#98 step 3a).
 *
 * Normal TWAI mode at CONFIG_FIREFLY_GW_SOURCE_ADDR when CAN publishing is
 * enabled, listen-only otherwise. Logic follows the panels' main/twai_tasks.c
 * and main/state_manager.c (near-copy rule: the installed panels keep their
 * own copies).
 *
 *   can_rx (prio 12): bus_survey, dimmer status table, tank table, thermostat
 *                     commands (0FFCA) -> callback
 *   can_tx (prio 11): drains the TX queue; bus-off recovery. Nothing else
 *                     ever blocks on the bus.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#include "firefly_dgn.h"
#include "rvc_protocol.h"

esp_err_t gw_can_start(void);

/* True once the driver is running in normal (transmitting) mode. */
bool gw_can_can_transmit(void);

/* Queues one of our DGN frames (priority 6, our source address). Never
 * blocks; false if the queue is full or CAN is listen-only. */
bool gw_can_send_dgn(uint32_t dgn, const uint8_t data[FDGN_LEN]);

/* Queues a DC_DIMMER_COMMAND_2 for one instance. Never blocks. */
bool gw_can_send_dimmer(uint8_t instance, rvc_dimmer_cmd_t cmd, uint8_t level, uint8_t duration);

/* Called (from can_rx) for every real DC_DIMMER_STATUS_3 CHANGE. */
typedef void (*gw_can_status_cb_t)(uint8_t instance, uint8_t level, bool on, void *ctx);
void gw_can_set_status_cb(gw_can_status_cb_t cb, void *ctx);

/* True while the G6's heartbeat is arriving. Until it has been heard once,
 * every send is refused (#134). */
bool gw_can_g6_alive(void);

/* One dimmer instance's last status. False if it has never been heard or the
 * G6 has gone quiet (then the stored value is a memory, not a state). */
bool gw_can_get_dimmer(uint8_t instance, bool *on);

/* Calls cb for every dimmer instance seen so far (the 30 s resync). */
void gw_can_for_each_status(gw_can_status_cb_t cb, void *ctx);

/* Calls cb for every tank instance seen so far. */
typedef void (*gw_can_tank_cb_t)(uint8_t instance, uint8_t percent, bool valid, void *ctx);
void gw_can_for_each_tank(gw_can_tank_cb_t cb, void *ctx);

/* Called (from can_rx) for each valid 0FFCA thermostat command. */
typedef void (*gw_can_hvac_cmd_cb_t)(const fdgn_hvac_cmd_t *cmd, uint8_t source_addr, void *ctx);
void gw_can_set_hvac_cmd_cb(gw_can_hvac_cmd_cb_t cb, void *ctx);

/* Called (from can_rx) for each valid 0FFCE dump-valve command. */
typedef void (*gw_can_valve_cmd_cb_t)(const fdgn_valve_cmd_t *cmd, uint8_t source_addr, void *ctx);
void gw_can_set_valve_cmd_cb(gw_can_valve_cmd_cb_t cb, void *ctx);

/* One-shot log of bus state, our TX counters and the survey table. */
void gw_can_report(void);
