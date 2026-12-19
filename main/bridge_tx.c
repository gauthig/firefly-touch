#include "bridge_tx.h"

#include "panel_config.h"

#if PANEL_HAS_EASYTOUCH
#include "easytouch_client.h"
#endif
#if PANEL_WANTS_HVAC_CONTROL && PANEL_HAS_CAN
#include "firefly_dgn.h"
#include "twai_tasks.h"
#elif PANEL_WANTS_HVAC_CONTROL
#include "espnow_link.h"
#endif

#if PANEL_HAS_THERMOSTAT
bool bridge_enqueue_hvac_change(const easytouch_change_t *change)
{
#if PANEL_HAS_EASYTOUCH
    return easytouch_client_submit_change(change);
#elif PANEL_WANTS_HVAC_CONTROL && PANEL_HAS_CAN
    /* A CAN panel: the gateway's thermostat-command DGN (0FFCA), one frame
     * per field, exactly as the ESP-NOW path splits them (#117). */
    bool sent = false;
    uint8_t f[FDGN_LEN];
    fdgn_hvac_cmd_t m = { .zone = change->zone };
    if (change->set_mode) {
        m.op = FDGN_HVAC_OP_MODE;    m.arg = change->mode;
        fdgn_encode_hvac_cmd(&m, f);
        sent |= twai_enqueue_raw(FDGN_HVAC_CMD, f);
    }
    if (change->set_cool_sp) {
        m.op = FDGN_HVAC_OP_COOL_SP; m.arg = change->cool_sp;
        fdgn_encode_hvac_cmd(&m, f);
        sent |= twai_enqueue_raw(FDGN_HVAC_CMD, f);
    }
    if (change->set_heat_sp) {
        m.op = FDGN_HVAC_OP_HEAT_SP; m.arg = change->heat_sp;
        fdgn_encode_hvac_cmd(&m, f);
        sent |= twai_enqueue_raw(FDGN_HVAC_CMD, f);
    }
    return sent;
#elif PANEL_WANTS_HVAC_CONTROL
    bool sent = false;
    espnow_hvac_cmd_msg_t m = { .zone = change->zone };
    if (change->set_mode) {
        m.op = ESPNOW_HVAC_OP_SET_MODE;    m.arg = change->mode;
        sent |= espnow_link_send_hvac_cmd(&m);
    }
    if (change->set_cool_sp) {
        m.op = ESPNOW_HVAC_OP_SET_COOL_SP; m.arg = change->cool_sp;
        sent |= espnow_link_send_hvac_cmd(&m);
    }
    if (change->set_heat_sp) {
        m.op = ESPNOW_HVAC_OP_SET_HEAT_SP; m.arg = change->heat_sp;
        sent |= espnow_link_send_hvac_cmd(&m);
    }
    return sent;
#else
    (void)change;
    return false;
#endif
}
#endif

#if PANEL_HAS_CAN

#include "twai_tasks.h"

bool bridge_enqueue_dimmer_cmd(uint8_t instance, rvc_dimmer_cmd_t cmd,
                               uint8_t level, uint8_t duration)
{
    return twai_enqueue_dimmer_cmd(instance, cmd, level, duration);
}

bool bridge_enqueue_dimmer_group_cmd(uint8_t group, rvc_dimmer_cmd_t cmd,
                                     uint8_t level)
{
    return twai_enqueue_dimmer_group_cmd(group, cmd, level);
}

#else /* !PANEL_HAS_CAN — relay to the bridge panel over ESP-NOW */

#include "espnow_link.h"

bool bridge_enqueue_dimmer_cmd(uint8_t instance, rvc_dimmer_cmd_t cmd,
                               uint8_t level, uint8_t duration)
{
    const espnow_cmd_msg_t msg = {
        .instance = instance,
        .command = cmd,
        .level = level,
        .duration = duration,
    };
    return espnow_link_send_cmd(&msg);
}

/*
 * Group addressing does not cross the ESP-NOW link: espnow_cmd_msg_t has no
 * group field, and adding one would change a wire format that is pinned by a
 * _Static_assert and shared with panels flashed one at a time.
 *
 * Unreachable in practice — PANEL_BTN_LIGHT_MASTER is #error-guarded against
 * !PANEL_HAS_CAN — so this exists to keep the two branches symmetrical rather
 * than to be called. If a remote panel ever needs a master, relay it as an
 * explicit command the bridge expands, don't widen the frame.
 */
bool bridge_enqueue_dimmer_group_cmd(uint8_t group, rvc_dimmer_cmd_t cmd,
                                     uint8_t level)
{
    (void)group;
    (void)cmd;
    (void)level;
    return false;
}

#endif

#if PANEL_HAS_VALVE_CONTROL
#if PANEL_IS_BRIDGE
/*
 * mid_coach is PANEL_HAS_CAN=1, but until epic #98 step E it still owns the
 * direct link to the valve node: its own second ESP-NOW peer
 * (espnow_link_add_valve_peer(), wired in main/main.c).
 */
#include "espnow_link.h"

bool bridge_enqueue_valve_cmd(uint8_t valve, uint8_t action)
{
    const espnow_valve_cmd_msg_t msg = { .valve = valve, .action = action };
    return espnow_link_send_valve_cmd(&msg);
}
#else
/* CAN-only panel: the gateway relays it to the valve node (#121). */
#include "firefly_dgn.h"

_Static_assert((int)FDGN_VALVE_ACT_CLOSE == (int)BRIDGE_VALVE_ACTION_CLOSE &&
               (int)FDGN_VALVE_ACT_OPEN == (int)BRIDGE_VALVE_ACTION_OPEN,
               "valve actions must match the 0FFCE encoding");

bool bridge_enqueue_valve_cmd(uint8_t valve, uint8_t action)
{
    if (valve > 1u || action > BRIDGE_VALVE_ACTION_OPEN) {
        return false;
    }
    const fdgn_valve_cmd_t m = { .valve = valve, .action = action };
    uint8_t f[FDGN_LEN];
    fdgn_encode_valve_cmd(&m, f);
    return twai_enqueue_raw(FDGN_VALVE_CMD, f);
}
#endif
#endif
