/*
 * firefly-touch — RV-C touchscreen wall panel for a Firefly G6A multiplex
 * coach.
 *
 * A wired panel is a peer on the 250 kbps RV-C bus and takes everything from
 * it, including the gateway's own DGNs (dgn_rx.c). It runs no Wi-Fi. A
 * wireless panel (PANEL_HAS_CAN 0) has no bus: the gateway passes lights and
 * readings to it in signed ESP-NOW frames and puts its commands on the bus.
 *
 * Tasks:
 *   core 0: twai_rx (12), twai_tx (11), state_mgr / tank_mgr (9), dgn_rx (8)
 *           wireless panel instead: espnow_rx (10)
 *   core 1: LVGL via esp_lvgl_port (4)
 */
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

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

#if !PANEL_HAS_CAN
#include "espnow_link.h"
#include "fw_receiver.h"
#include "fw_update.h"
#endif

static const char *TAG = "main";

#if !PANEL_HAS_CAN
/* All three run in espnow_rx_task; each ui_on_*() takes the LVGL lock. */
static void remote_status_rx(const espnow_status_msg_t *msg, void *ctx)
{
    (void)ctx;
    ui_on_status(msg->instance, msg->level, msg->on);
}

/* A dump-valve position, from the valve node itself or repeated by the
 * gateway: this panel has no valve buttons, only the header's warning. */
static void remote_valve_rx(const espnow_valve_status_msg_t *msg, void *ctx)
{
    (void)ctx;
    const ui_valve_status_t vs = { .valve = msg->valve, .position = msg->position };
    ui_on_valve_status(&vs);
}
static void remote_telem_rx(const espnow_telem_msg_t *msg, void *ctx)
{
    (void)ctx;
    switch (msg->kind) {
    case ESPNOW_TELEM_TANK:
        ui_on_tank_status(msg->tank.instance, msg->tank.percent,
                          msg->tank.valid != 0);
        break;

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

#if PANEL_HAS_THERMOSTAT
    case ESPNOW_TELEM_HVAC: {
        /* One zone per frame; rebuild the whole easytouch_status_t here as
         * dgn_rx.c does on a wired panel. */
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

#if !PANEL_HAS_CAN && CONFIG_FIREFLY_ESPNOW_FW_FRAMES
/* Remote updates through the services hub (#140). A new image keeps itself
 * once it has run for 30 s with its radio up (a crash or hang before then
 * rolls it back). The gateway being away is not a fault of the image. */
#define FW_CONFIRM_AFTER_MS 30000u

static void fw_confirm_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(FW_CONFIRM_AFTER_MS));
    fw_receiver_confirm(true);
    vTaskDelete(NULL);
}

static void fw_start(void)
{
    const fw_receiver_cfg_t fw = {
        .role = FW_ROLE_BEDROOM_REMOTE,   /* the one wireless panel today */
        .ver_major = FIREFLY_VERSION_MAJOR,
        .ver_minor = PANEL_VERSION_MINOR,
    };
    if (fw_receiver_start(&fw) == ESP_OK) {
        xTaskCreate(fw_confirm_task, "fw_confirm", 3072, NULL, 3, NULL);
    }
}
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

#if !PANEL_HAS_CAN
    ESP_ERROR_CHECK(espnow_link_init());
    espnow_link_set_status_rx_cb(remote_status_rx, NULL);
    espnow_link_set_valve_status_rx_cb(remote_valve_rx, NULL);
    espnow_link_set_telem_rx_cb(remote_telem_rx, NULL);
#if CONFIG_FIREFLY_ESPNOW_FW_FRAMES
    fw_start();
#endif
#endif

    ESP_LOGI(TAG, "up");
}
