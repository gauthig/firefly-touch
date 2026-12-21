#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "panel_config.h"
#include "rvc_protocol.h"

#if PANEL_HAS_THERMOSTAT
#include "easytouch_protocol.h"
#endif

/*
 * Single injection point ui.c's panel_send_cb() uses to send a dimmer
 * command "out toward the bus". The concrete backend is selected at build
 * time by PANEL_HAS_CAN (panel_config.h): real CAN via
 * twai_enqueue_dimmer_cmd() on a CAN-connected panel, or an ESP-NOW frame
 * to the bridge panel on a remote (PANEL_HAS_CAN=0) panel. Same
 * non-blocking, drop-with-a-warning-if-full contract as
 * twai_enqueue_dimmer_cmd() either way — safe to call from the LVGL task.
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

#if PANEL_HAS_THERMOSTAT
/*
 * Single injection point ui_thermostat's controls use to apply a change.
 * Resolves at build time:
 *   - PANEL_HAS_EASYTOUCH  -> easytouch_client_submit_change() (local BLE)
 *   - PANEL_WANTS_HVAC_CONTROL -> espnow_link_send_hvac_cmd() to hvac_panel
 * Only the fields whose set_* flag is set are acted on; over ESP-NOW each
 * becomes its own tiny frame (mode / cool_sp / heat_sp). Safe from the LVGL
 * task. Returns false if there is no delivery path configured.
 */
bool bridge_enqueue_hvac_change(const easytouch_change_t *change);
#endif
