#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "panel_config.h"
#include "rvc_protocol.h"

#if PANEL_HAS_THERMOSTAT
#include "easytouch_protocol.h"
#endif

/*
 * The one place the UI sends through. Chosen at build time by PANEL_HAS_CAN:
 * the CAN TX queue on a wired panel, a signed ESP-NOW frame to the gateway on
 * a wireless one. Never blocks; a full queue drops the command with a warning.
 * Safe from the LVGL task.
 */
bool bridge_enqueue_dimmer_cmd(uint8_t instance, rvc_dimmer_cmd_t cmd,
                               uint8_t level, uint8_t duration);

/*
 * DrainMaster valve command (PANEL_HAS_VALVE_CONTROL panels only): the DGN
 * 0FFCE, which the gateway passes to the valve node. `action` is one of the
 * two values below.
 */
bool bridge_enqueue_valve_cmd(uint8_t valve, uint8_t action);

/* Same numbers as fdgn_valve_action_t; bridge_tx.c checks. */
#define BRIDGE_VALVE_ACTION_CLOSE 0u
#define BRIDGE_VALVE_ACTION_OPEN  1u

#if PANEL_HAS_UPDATE_NET
/* Ask the services hub to turn its update network on or off (#140 step 5): a
 * signed NET_CMD. One frame, no retry; ui_update_net repeats it. */
bool bridge_enqueue_update_net(bool on);
/* Pairing (#154): a signed PAIR_CMD, action 1 open / 2 cancel / 3 forget. One
 * frame; ui_update_net repeats it until the hub echoes req. */
bool bridge_enqueue_pair(uint8_t action, uint16_t req);
#endif

#if PANEL_HAS_THERMOSTAT
/*
 * A thermostat change for the gateway: DGN 0FFCA, or a signed HVAC_CMD. Only
 * the fields whose set_* flag is set are sent, one frame each. Returns false
 * if nothing could be sent.
 */
bool bridge_enqueue_hvac_change(const easytouch_change_t *change);
#endif
