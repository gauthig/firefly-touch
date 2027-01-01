#include "bridge_tx.h"

#include "panel_config.h"

#if PANEL_HAS_CAN
#include "firefly_dgn.h"
#include "twai_tasks.h"
#else
#include "espnow_link.h"
#endif

#if PANEL_HAS_UPDATE_NET
#include "espnow_link.h"
#include "fw_update.h"

bool bridge_enqueue_update_net(bool on)
{
#if CONFIG_FIREFLY_ESPNOW_FW_FRAMES
    const fw_net_cmd_t c = { .role = PANEL_FW_ROLE, .action = on ? FW_NET_ON : FW_NET_OFF };
    uint8_t buf[FW_NET_CMD_LEN];
    return espnow_link_send_fw(ESPNOW_FW_FRAME_NET_CMD, buf, fw_wire_net_cmd(&c, buf));
#else
    (void)on;
    return false;   /* no radio on this build */
#endif
}

bool bridge_enqueue_pair(uint8_t action, uint16_t req)
{
#if CONFIG_FIREFLY_ESPNOW_FW_FRAMES
    const fw_pair_cmd_t c = { .role = PANEL_FW_ROLE, .action = action, .req = req };
    uint8_t buf[FW_PAIR_CMD_LEN];
    return espnow_link_send_fw(ESPNOW_FW_FRAME_PAIR_CMD, buf, fw_wire_pair_cmd(&c, buf));
#else
    (void)action;
    (void)req;
    return false;
#endif
}
#endif

#if PANEL_HAS_THERMOSTAT
bool bridge_enqueue_hvac_change(const easytouch_change_t *change)
{
#if PANEL_HAS_CAN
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
#else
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
#endif
}
#endif

#if PANEL_HAS_CAN

bool bridge_enqueue_dimmer_cmd(uint8_t instance, rvc_dimmer_cmd_t cmd,
                               uint8_t level, uint8_t duration)
{
    return twai_enqueue_dimmer_cmd(instance, cmd, level, duration);
}

#else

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

#endif

#if PANEL_HAS_VALVE_CONTROL
/* The gateway passes it to the valve node (#124). */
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
