/*
 * firefly-touch — RV-C touchscreen wall panel for a Firefly G6A multiplex
 * coach. Each CAN-connected panel is an independent peer node on the
 * 250 kbps RV-C bus; there is no hub, the bus is the shared state.
 *
 * A PANEL_HAS_CAN=0 panel (panel_config.h) has no CAN wiring at all — it
 * relays commands/status to/from a PANEL_IS_BRIDGE panel over ESP-NOW
 * instead (components/espnow_link). mid_coach is PANEL_IS_BRIDGE=1: it
 * runs the normal CAN stack AND the ESP-NOW side, forwarding one to the
 * other.
 *
 * Task map:
 *   core 0: twai_rx_task (12) / twai_tx_task (11) / espnow_rx_task (10,
 *           if PANEL_IS_BRIDGE or !PANEL_HAS_CAN) / state_mgr (9)
 *   core 1: LVGL task via esp_lvgl_port (4)
 */
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"

#include "esp_log.h"

#include "board.h"
#include "firefly_version.h"
#include "panel_config.h"
#include "ui.h"

#if PANEL_HAS_CAN
#include "twai_tasks.h"
#endif

#if PANEL_DGN_RX
#include "dgn_rx.h"
#endif

#if PANEL_IS_BRIDGE
#include "state_manager.h"
#endif

#if !PANEL_HAS_CAN || PANEL_IS_BRIDGE || PANEL_WANTS_TELEMETRY || PANEL_HVAC_BRIDGE
#include "espnow_link.h"
#endif

#if PANEL_HAS_EASYTOUCH
#include "easytouch_client.h"
#endif

static const char *TAG = "main";

#if PANEL_HAS_EASYTOUCH
#define HVAC_PUMP_PERIOD_MS 1000
/* Re-broadcast every zone once per this many pump ticks. */
#define HVAC_BROADCAST_EVERY_N ((CONFIG_FIREFLY_HVAC_BROADCAST_INTERVAL_MS + \
                                 HVAC_PUMP_PERIOD_MS - 1) / HVAC_PUMP_PERIOD_MS)

/* Pull the latest thermostat reading from the on-panel BLE client into the
 * local UI once a second, and (every HVAC_BROADCAST_EVERY_N ticks) broadcast
 * each present zone over ESP-NOW so panels with no BLE link can display it.
 * The client owns the BLE poll cadence; this just moves what it has. */
static void hvac_pump_timer_cb(TimerHandle_t t)
{
    (void)t;
    easytouch_status_t st;
    const bool have = easytouch_client_get_status(&st);
    ui_on_hvac_status(have ? &st : NULL, have && easytouch_client_healthy());

#if PANEL_HVAC_BRIDGE
    static uint32_t tick;
    if (have && (tick++ % HVAC_BROADCAST_EVERY_N) == 0) {
        for (uint8_t z = 0; z < EASYTOUCH_MAX_ZONES; z++) {
            const easytouch_zone_t *src = &st.zones[z];
            if (!src->present) {
                continue;
            }
            espnow_telem_msg_t msg = { .kind = ESPNOW_TELEM_HVAC };
            msg.hvac.zone = z;
            msg.hvac.flags = ESPNOW_HVAC_FLAG_PRESENT;
            msg.hvac.mode = src->mode;
            msg.hvac.current_mode = src->current_mode;
            /* Fan for the selected mode -- the receiver puts it back in the
             * right slot for fan_for_mode(). */
            switch (src->mode) {
            case EASYTOUCH_MODE_COOL:     msg.hvac.fan = src->cool_fan; break;
            case EASYTOUCH_MODE_HEAT:
            case EASYTOUCH_MODE_AQUA_HOT: msg.hvac.fan = src->heat_fan; break;
            case EASYTOUCH_MODE_AUTO:     msg.hvac.fan = src->auto_fan; break;
            case EASYTOUCH_MODE_FAN:      msg.hvac.fan = src->fan_only; break;
            default:                      msg.hvac.fan = 0; break;
            }
            msg.hvac.inside_f = src->inside_f;
            msg.hvac.cool_sp = src->cool_sp;
            msg.hvac.heat_sp = src->heat_sp;
            msg.hvac.auto_heat_sp = src->auto_heat_sp;
            msg.hvac.auto_cool_sp = src->auto_cool_sp;
            espnow_link_send_telemetry(&msg);
        }
    }
#endif
}
#endif

#if PANEL_HVAC_BRIDGE
/* A thermostat command relayed from another panel -- translate to an
 * easytouch_change_t and hand it to the local client, exactly like a local
 * tap does via bridge_tx.c. */
static void hvac_cmd_rx(const espnow_hvac_cmd_msg_t *msg, void *ctx)
{
    (void)ctx;
    ESP_LOGI(TAG, "hvac cmd from panel: zone %u op %u arg %u", msg->zone, msg->op, msg->arg);
    easytouch_change_t c = { .zone = msg->zone };
    switch (msg->op) {
    case ESPNOW_HVAC_OP_SET_MODE:    c.set_mode = true;    c.mode = msg->arg;    break;
    case ESPNOW_HVAC_OP_SET_COOL_SP: c.set_cool_sp = true; c.cool_sp = msg->arg; break;
    case ESPNOW_HVAC_OP_SET_HEAT_SP: c.set_heat_sp = true; c.heat_sp = msg->arg; break;
    default: return;
    }
    easytouch_client_submit_change(&c);
}
#endif

#if !PANEL_HAS_CAN && !PANEL_ESPNOW_TELEMETRY_ONLY && !PANEL_HVAC_BRIDGE
/* Remote panel: apply a status update relayed from the bridge directly to
 * the UI. There is no local state_mgr/bus-truth table here — the bridge
 * panel owns that; this is purely a display of what it reports.
 * ui_on_status() takes the LVGL lock itself, so this is safe to call from
 * espnow_rx_task's context.
 *
 * A PANEL_ESPNOW_TELEMETRY_ONLY panel (hvac_panel) has no dimmer buttons and
 * sends no commands, so it takes the peerless telemetry role instead and
 * never wires this up. */
static void remote_status_rx(const espnow_status_msg_t *msg, void *ctx)
{
    (void)ctx;
    ui_on_status(msg->instance, msg->level, msg->on);
}
#endif

#if !PANEL_HAS_CAN || PANEL_WANTS_TELEMETRY || PANEL_IS_BRIDGE
/*
 * Read-only telemetry broadcast by some other node — the basement BLE proxy
 * (shore power) or the bridge panel (tank levels). Unlike status frames
 * these are unencrypted broadcasts from a node that is not our peer, which
 * is acceptable precisely because nothing here actuates anything: it is all
 * display.
 *
 * Tank telemetry deliberately re-enters through ui_on_tank_status(), the
 * same entry point the bridge's own CAN-fed tanks use, so a remote panel
 * with tank gauges needs no special handling at all.
 *
 * Also used by a CAN-connected panel that sets PANEL_WANTS_TELEMETRY: the
 * battery packs and the Power Watchdog are reachable ONLY as broadcasts
 * from the basement proxy, so a panel showing them needs this regardless of
 * having its own bus. Such a panel gets tank readings from both CAN and
 * these broadcasts; they carry the same numbers, so whichever arrives last
 * simply wins.
 *
 * And by the BRIDGE, for the same reason (issue #57). Being the bridge
 * grants no access to the proxy's BLE data — that arrives as an ordinary
 * broadcast like it does anywhere else. The bridge is additionally the tank
 * telemetry PRODUCER, so it may now see tank frames it broadcast itself;
 * that is harmless for exactly the reason above, the numbers are identical.
 */
static void remote_telem_rx(const espnow_telem_msg_t *msg, void *ctx)
{
    (void)ctx;
    switch (msg->kind) {
    case ESPNOW_TELEM_TANK:
        ui_on_tank_status(msg->tank.instance, msg->tank.percent,
                          msg->tank.valid != 0);
        break;

#if PANEL_DGN_RX
    /* Battery, shore and solar come from the gateway's DGNs on CAN
     * (dgn_rx.c). The gateway also still broadcasts them here during the
     * changeover; taking both would just be two writers of one reading. */
    case ESPNOW_TELEM_SHORE_POWER:
    case ESPNOW_TELEM_BATTERY:
    case ESPNOW_TELEM_SOLAR:
        break;
#else
    case ESPNOW_TELEM_SHORE_POWER: {
        ui_shore_power_t sp = {
            .line_count   = msg->shore.line_count,
            .error_code   = msg->shore.error_code,
            .frequency_hz = (float)msg->shore.frequency_chz / 100.0f,
        };
        for (int i = 0; i < 2; i++) {
            sp.volts[i] = (float)msg->shore.volts_dv[i] / 10.0f;
            sp.amps[i]  = (float)msg->shore.amps_da[i] / 10.0f;
            sp.watts[i] = (float)msg->shore.watts[i];
        }
        ui_on_shore_power(&sp);
        break;
    }

    case ESPNOW_TELEM_BATTERY: {
        const espnow_battery_msg_t *b = &msg->battery;
        ui_battery_pack_t pack = {
            .slot             = b->slot,
            .online           = (b->flags & ESPNOW_BATTERY_FLAG_ONLINE) != 0,
            .soc_percent      = b->soc_percent,
            .voltage_v        = (float)b->volts_cv / 100.0f,
            .current_a        = (float)b->current_da / 10.0f,
            .residual_ah      = (float)b->residual_dah / 10.0f,
            .full_capacity_ah = (float)b->full_dah / 10.0f,
            .temp_valid       = (b->flags & ESPNOW_BATTERY_FLAG_TEMP_VALID) != 0,
            .temp_min_c       = (float)b->temp_min_dc / 10.0f,
            .temp_max_c       = (float)b->temp_max_dc / 10.0f,
        };
        ui_on_battery_status(&pack);
        break;
    }

    case ESPNOW_TELEM_SOLAR: {
        const espnow_solar_msg_t *sol = &msg->solar;
        const ui_solar_status_t solar = {
            .online            = (sol->flags & ESPNOW_SOLAR_FLAG_ONLINE) != 0,
            .charge_state      = sol->charge_state,
            .battery_soc       = sol->battery_soc,
            .battery_volts     = sol->battery_volts_cv / 100.0f,
            .pv_volts          = sol->pv_volts_cv / 100.0f,
            .pv_amps           = sol->pv_current_ca / 100.0f,
            .pv_watts          = (float)sol->pv_watts,
            /* The producer only sends temperatures with a live reading, so
             * "online" is also what makes them meaningful. */
            .temp_valid        = (sol->flags & ESPNOW_SOLAR_FLAG_ONLINE) != 0,
            .controller_temp_f = sol->controller_temp_df / 10.0f,
            .battery_temp_f    = sol->battery_temp_df / 10.0f,
        };
        ui_on_solar_status(&solar);
        break;
    }
#endif

#if PANEL_HAS_THERMOSTAT && !PANEL_HAS_EASYTOUCH
    case ESPNOW_TELEM_HVAC: {
        /* One zone per frame; rebuild the whole easytouch_status_t here so
         * the widget sees the same shape it does on hvac_panel. */
        static easytouch_status_t s_hvac_rx;
        const espnow_hvac_msg_t *h = &msg->hvac;
        if (h->zone >= EASYTOUCH_MAX_ZONES) {
            break;
        }
        easytouch_zone_t *z = &s_hvac_rx.zones[h->zone];
        memset(z, 0, sizeof(*z));
        z->present = (h->flags & ESPNOW_HVAC_FLAG_PRESENT) != 0;
        z->mode = h->mode;
        z->current_mode = h->current_mode;
        z->inside_f = h->inside_f;
        z->cool_sp = h->cool_sp;
        z->heat_sp = h->heat_sp;
        z->auto_heat_sp = h->auto_heat_sp;
        z->auto_cool_sp = h->auto_cool_sp;
        /* Put the one fan value back where fan_for_mode() will find it. */
        switch (h->mode) {
        case EASYTOUCH_MODE_COOL:     z->cool_fan = h->fan; break;
        case EASYTOUCH_MODE_HEAT:
        case EASYTOUCH_MODE_AQUA_HOT: z->heat_fan = h->fan; break;
        case EASYTOUCH_MODE_AUTO:     z->auto_fan = h->fan; break;
        case EASYTOUCH_MODE_FAN:      z->fan_only = h->fan; break;
        default: break;
        }
        uint8_t mask = 0, n = 0;
        for (uint8_t i = 0; i < EASYTOUCH_MAX_ZONES; i++) {
            if (s_hvac_rx.zones[i].present) { mask |= (uint8_t)(1u << i); n++; }
            if (s_hvac_rx.zones[i].current_mode != EASYTOUCH_CURRENT_IDLE) {
                s_hvac_rx.system_active = true;
            }
        }
        s_hvac_rx.present_mask = mask;
        s_hvac_rx.zone_count = n;
        ui_on_hvac_status(&s_hvac_rx, true);
        break;
    }
#endif

    default:
        break;   /* newer producer, unknown measurement — ignore quietly */
    }
}
#endif

#if PANEL_IS_BRIDGE
#define ESPNOW_RESYNC_PERIOD_MS 30000

/* Remote panel -> bridge: relay onto the real bus exactly like a local
 * button press would (twai_enqueue_dimmer_cmd() is the same non-blocking,
 * drop-if-full entry point ui.c uses). */
static void bridge_cmd_rx(const espnow_cmd_msg_t *msg, void *ctx)
{
    (void)ctx;
    twai_enqueue_dimmer_cmd(msg->instance, msg->command, msg->level, msg->duration);
}

/* Bridge -> remote panel: forward every real state_mgr change. */
static void bridge_forward_status(uint8_t instance, uint8_t level, bool on, void *ctx)
{
    (void)ctx;
    const espnow_status_msg_t msg = { .instance = instance, .level = level, .on = on };
    espnow_link_send_status(&msg);
}

/* Status broadcasts are best-effort (no ack, same as RV-C status frames
 * themselves) — periodically push a full snapshot so a remote panel that
 * missed one, or just rebooted/reconnected, self-heals instead of staying
 * stale until the next incidental bus change. */
static void bridge_resync_timer_cb(TimerHandle_t t)
{
    (void)t;
    state_manager_for_each_known(bridge_forward_status, NULL);
}

#if PANEL_HAS_VALVE_CONTROL
/* Valve node -> mid_coach: forward into the UI cache. Runs in
 * espnow_rx_task context, same as every other rx callback here -- ui.c's
 * ui_on_valve_status() takes the LVGL lock itself. */
static void bridge_valve_status_rx(const espnow_valve_status_msg_t *msg, void *ctx)
{
    (void)ctx;
    const ui_valve_status_t vs = { .valve = msg->valve, .position = msg->position };
    ui_on_valve_status(&vs);
}
#endif

#if PANEL_HAS_SCREEN_2
#define TANK_TELEMETRY_PERIOD_MS 5000

/*
 * Broadcast this panel's tank readings so read-only remotes can show them.
 * Only the bridge sees TANK_STATUS frames — it is the one with CAN wiring —
 * so it is the natural producer.
 *
 * Which instances to send is taken from PANEL_BUTTONS_2 rather than
 * hardcoded here, the same trick ui.c uses to find the GREY/BLACK buttons:
 * a panel broadcasts exactly the tanks it displays, so adding a fourth
 * sensor is still a panel-header-only change.
 */
static void tank_telemetry_timer_cb(TimerHandle_t t)
{
    (void)t;
    for (uint32_t i = 0; i < PANEL_BUTTON_COUNT_2; i++) {
        const panel_btn_def_t *def = &PANEL_BUTTONS_2[i];
        if (def->type != PANEL_BTN_TANK_LEVEL || def->instance_count == 0) {
            continue;
        }
        uint8_t percent = 0;
        const bool valid = state_manager_get_tank(def->instances[0], &percent);

        espnow_telem_msg_t msg = { .kind = ESPNOW_TELEM_TANK };
        msg.tank.instance = def->instances[0];
        msg.tank.percent = percent;
        /* Send invalid readings too: a remote must be able to tell "no
         * reading" from "0 %", and silence alone can't distinguish a dry
         * tank from a dead bridge. */
        msg.tank.valid = valid ? 1u : 0u;
        espnow_link_send_telemetry(&msg);
    }
}
#endif
#endif

void app_main(void)
{
    ESP_LOGI(TAG, "firefly-touch panel '%s' (index %d) " FIREFLY_VERSION_FMT,
             PANEL_NAME, PANEL_INDEX, FIREFLY_VERSION_ARGS);

    /* Display + touch + LVGL (core 1). */
    ESP_ERROR_CHECK(board_display_init());

    /* Build the screen before bus/link traffic starts flowing so the first
     * status update lands on live widgets. */
    ui_init();

#if PANEL_HAS_CAN
    ESP_LOGI(TAG, "RV-C source addr 0x%02X", PANEL_SOURCE_ADDR);
    ESP_ERROR_CHECK(board_twai_init());
#if PANEL_DGN_RX
    /* Before the CAN tasks, so the first gateway frame has somewhere to go. */
    ESP_ERROR_CHECK(dgn_rx_start());
#endif
    ESP_ERROR_CHECK(twai_tasks_start());
#endif

#if PANEL_IS_BRIDGE
    ESP_ERROR_CHECK(espnow_link_init(ESPNOW_ROLE_BRIDGE));
    espnow_link_set_cmd_rx_cb(bridge_cmd_rx, NULL);
    /* The bridge listens to the broadcast channel too, for the battery bank
     * and shore power that exist only on the proxy's BLE links. The
     * broadcast peer is registered for every role, so these frames were
     * already arriving — they just had nowhere to go until now. */
    espnow_link_set_telem_rx_cb(remote_telem_rx, NULL);
    state_manager_register_status_sink(bridge_forward_status, NULL);
#if PANEL_HAS_VALVE_CONTROL
    /* Not ESP_ERROR_CHECK: a bad or placeholder CONFIG_FIREFLY_ESPNOW_VALVE_
     * PEER_MAC (it lives in a gitignored per-machine sdkconfig) must degrade
     * to "valve control off", never boot-loop an installed panel. */
    if (espnow_link_add_valve_peer() != ESP_OK) {
        ESP_LOGW(TAG, "valve peer not added -- valve buttons will not actuate");
    }
    espnow_link_set_valve_status_rx_cb(bridge_valve_status_rx, NULL);
#endif
    TimerHandle_t resync_timer = xTimerCreate(
        "espnow_resync", pdMS_TO_TICKS(ESPNOW_RESYNC_PERIOD_MS), pdTRUE, NULL,
        bridge_resync_timer_cb);
    if (resync_timer != NULL) {
        xTimerStart(resync_timer, 0);
    } else {
        ESP_LOGW(TAG, "failed to create ESP-NOW resync timer");
    }
#if PANEL_HAS_SCREEN_2
    TimerHandle_t tank_timer = xTimerCreate(
        "tank_telem", pdMS_TO_TICKS(TANK_TELEMETRY_PERIOD_MS), pdTRUE, NULL,
        tank_telemetry_timer_cb);
    if (tank_timer != NULL) {
        xTimerStart(tank_timer, 0);
    } else {
        ESP_LOGW(TAG, "failed to create tank telemetry timer");
    }
#endif
#elif PANEL_HVAC_BRIDGE
    /* hvac_panel: holds the EasyTouch BLE link, and bridges thermostat
     * commands from other panels to it. It sends no unicast itself; its
     * peers (RX_PEER_MAC_1/_2 = the panels it accepts commands from) are
     * added by espnow_link_init from Kconfig. It also broadcasts HVAC
     * telemetry (hvac_pump_timer_cb) and consumes battery/shore/tank
     * telemetry for its own screens. */
    ESP_ERROR_CHECK(espnow_link_init(ESPNOW_ROLE_BRIDGE));
    espnow_link_set_hvac_cmd_rx_cb(hvac_cmd_rx, NULL);
    espnow_link_set_telem_rx_cb(remote_telem_rx, NULL);
#elif PANEL_ESPNOW_TELEMETRY_ONLY
    /* Non-CAN panel that sends no commands: peerless telemetry role, same as
     * a CAN panel with PANEL_WANTS_TELEMETRY. */
    ESP_ERROR_CHECK(espnow_link_init(ESPNOW_ROLE_TELEMETRY));
    espnow_link_set_telem_rx_cb(remote_telem_rx, NULL);
#elif !PANEL_HAS_CAN
    ESP_ERROR_CHECK(espnow_link_init(ESPNOW_ROLE_REMOTE));
    espnow_link_set_status_rx_cb(remote_status_rx, NULL);
    espnow_link_set_telem_rx_cb(remote_telem_rx, NULL);
#elif PANEL_WANTS_TELEMETRY
    /* Telemetry role = no unicast peer at all: this panel drives its own
     * loads over CAN and only LISTENS to the broadcast channel, for the
     * battery bank and shore power that live on the proxy's BLE links.
     * Nothing it receives here actuates anything. */
    ESP_ERROR_CHECK(espnow_link_init(ESPNOW_ROLE_TELEMETRY));
    espnow_link_set_telem_rx_cb(remote_telem_rx, NULL);
#endif

#if PANEL_HAS_EASYTOUCH
    /* On-panel BLE link to the Micro-Air EasyTouch thermostat. Brings up
     * ble_host itself. Idles harmlessly if FIREFLY_EASYTOUCH_PASSWORD is
     * unset (e.g. a bench build). */
    ESP_ERROR_CHECK(easytouch_client_start());
    TimerHandle_t hvac_timer = xTimerCreate(
        "hvac_pump", pdMS_TO_TICKS(HVAC_PUMP_PERIOD_MS), pdTRUE, NULL,
        hvac_pump_timer_cb);
    if (hvac_timer != NULL) {
        xTimerStart(hvac_timer, 0);
    } else {
        ESP_LOGW(TAG, "failed to create HVAC pump timer");
    }
#endif

    ESP_LOGI(TAG, "up");
}
