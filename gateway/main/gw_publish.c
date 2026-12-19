/*
 * gw_publish — puts what the six BLE links read onto CAN as the v2 DGNs
 * (#98 step 3a). Layouts and rates: docs/RVC-CUSTOM-DGNS.md; encoding:
 * components/firefly_dgn (the single implementation of those layouts).
 *
 * Freshness follows the spec: a reading the gateway has goes out
 * periodically even when unchanged; a device it is configured for but cannot
 * reach goes out flagged offline (online = 0, values n/a); a device it has
 * never heard from at all is silence, which the panels already age out.
 */
#include "gw_publish.h"

#include <inttypes.h>
#include <math.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "firefly_dgn.h"
#include "gw_can.h"

#if CONFIG_FIREFLY_BATTERY_ENABLED
#include "jbd_bms_client.h"
#include "jbd_bms_protocol.h"
#endif
#if CONFIG_FIREFLY_WD_ENABLED
#include "hughes_wd_client.h"
#endif
#if CONFIG_FIREFLY_SOLAR_ENABLED
#include "renogy_solar_client.h"
#endif
#if CONFIG_FIREFLY_EASYTOUCH_ENABLED
#include "easytouch_client.h"
#endif
#if CONFIG_FIREFLY_GW_ESPNOW_ENABLED
#include "espnow_link.h"
#include "gw_valve.h"
#endif

static const char *TAG = "gw_pub";

/* Same idle band as jbd_bms_estimate_hours() and the panels' caption. */
#define BANK_IDLE_A 0.05f

/* Health flags in the heartbeat's byte 6 (the spec leaves them to us). */
#define GW_HEALTH_ESPNOW_UP   0x01u
#define GW_HEALTH_SIGNED      0x02u
#define GW_HEALTH_TEST_KEY    0x04u

static uint32_t s_sent[16];     /* per DGN, index = dgn - FDGN_FIRST */
static uint32_t s_failed;

static void send(uint32_t dgn, const uint8_t data[FDGN_LEN])
{
    if (gw_can_send_dgn(dgn, data)) {
        if (dgn >= FDGN_FIRST && dgn <= FDGN_LAST) {
            s_sent[dgn - FDGN_FIRST]++;
        }
    } else {
        s_failed++;
    }
}

/* ------------------------------------------------------------- HVAC ---- */

#if CONFIG_FIREFLY_EASYTOUCH_ENABLED
static uint8_t fan_for_mode(const easytouch_zone_t *z)
{
    switch (z->mode) {
    case EASYTOUCH_MODE_COOL:     return z->cool_fan;
    case EASYTOUCH_MODE_HEAT:
    case EASYTOUCH_MODE_AQUA_HOT: return z->heat_fan;
    case EASYTOUCH_MODE_AUTO:     return z->auto_fan;
    case EASYTOUCH_MODE_FAN:      return z->fan_only;
    default:                      return 0;
    }
}

static void publish_hvac(bool extras)
{
    static easytouch_status_t st;   /* large: keep it off the task stack */
    if (!easytouch_client_get_status(&st)) {
        return;                     /* never read: silence */
    }
    const bool fresh = easytouch_client_healthy();
    uint8_t out[FDGN_LEN];
    for (uint8_t z = 0; z < EASYTOUCH_MAX_ZONES && z < 4; z++) {
        const easytouch_zone_t *src = &st.zones[z];
        if (!src->present) {
            continue;
        }
        const fdgn_hvac_status_t hs = {
            .zone = z,
            .present = true,
            .fresh = fresh,
            .mode = src->mode,
            .current_mode = src->current_mode,
            .fan = fan_for_mode(src),
            .inside_f = src->inside_f,
            .cool_sp_f = src->cool_sp,
            .heat_sp_f = src->heat_sp,
        };
        fdgn_encode_hvac_status(&hs, out);
        send(FDGN_HVAC_STATUS, out);

        if (extras) {
            const fdgn_hvac_extras_t hx = {
                .zone = z,
                .auto_heat_sp_f = src->auto_heat_sp,
                .auto_cool_sp_f = src->auto_cool_sp,
                .age_s = FDGN_U8_NA,   /* the client exposes no read age */
                .fan_only = src->fan_only,
                .cool_fan = src->cool_fan,
                .heat_fan = src->heat_fan,
                .auto_fan = src->auto_fan,
            };
            fdgn_encode_hvac_extras(&hx, out);
            send(FDGN_HVAC_EXTRAS, out);
        }
    }
}
#endif

/* ---------------------------------------------------------- Battery ---- */

#if CONFIG_FIREFLY_BATTERY_ENABLED
static void pack_temps(const jbd_bms_status_t *s, float *lo, float *hi)
{
    *lo = NAN;
    *hi = NAN;
    for (uint8_t i = 0; i < s->temp_count && i < JBD_BMS_MAX_TEMPS; i++) {
        if (isnan(*lo) || s->temp_c[i] < *lo) {
            *lo = s->temp_c[i];
        }
        if (isnan(*hi) || s->temp_c[i] > *hi) {
            *hi = s->temp_c[i];
        }
    }
}

static void publish_batteries(bool detail)
{
    jbd_bms_status_t live[JBD_BMS_MAX_BATTERIES];
    uint8_t n_live = 0;
    uint8_t n_cfg = 0;
    uint8_t out[FDGN_LEN];

    for (uint8_t slot = 0; slot < JBD_BMS_MAX_BATTERIES && slot < 3; slot++) {
        if (!jbd_bms_slot_configured(slot)) {
            continue;
        }
        n_cfg++;
        jbd_bms_status_t st;
        const bool online = jbd_bms_get_status(slot, &st) && jbd_bms_healthy(slot);
        fdgn_batt_pack_t p = {
            .pack = (uint8_t)(slot + 1u),
            .online = online,
            .temps_valid = online && st.temp_count > 0,
            .soc_pct = online ? st.soc_percent : FDGN_U8_NA,
            .volts = online ? st.voltage_v : NAN,
            .amps = online ? st.current_a : NAN,
        };
        fdgn_encode_batt_pack(&p, out);
        send(fdgn_pack_dgn(p.pack), out);
        if (!online) {
            continue;
        }
        live[n_live++] = st;

        if (detail) {
            fdgn_pack_detail_t d = {
                .pack = p.pack,
                .residual_ah = st.residual_ah,
                .full_ah = st.full_capacity_ah,
            };
            pack_temps(&st, &d.temp_min_c, &d.temp_max_c);
            fdgn_encode_pack_detail(&d, out);
            send(FDGN_PACK_DETAIL, out);
        }
    }
    if (n_cfg == 0) {
        return;
    }

    /* The bank, with the same shared aggregation the panels run. */
    jbd_bms_bank_t bank;
    const bool have = jbd_bms_combine(live, n_live, &bank);
    const fdgn_bank_a_t a = {
        .bank = 1,
        .packs_configured = n_cfg,
        .packs_online = n_live,
        .soc_pct = have ? bank.soc_percent : FDGN_U8_NA,
        .volts = have ? bank.voltage_v : NAN,
        .amps = have ? bank.current_a : NAN,
    };
    fdgn_encode_bank_a(&a, out);
    send(FDGN_BANK_A, out);

    fdgn_bank_b_t b = {
        .bank = 1,
        .watts = have ? bank.power_w : NAN,
        .minutes_left = FDGN_U16_NA,
        .temp_high_c = (have && bank.temp_valid) ? bank.temp_max_c : NAN,
        .temp_low_c = (have && bank.temp_valid) ? bank.temp_min_c : NAN,
        .state = FDGN_BANK_IDLE,
    };
    if (have) {
        if (bank.current_a > BANK_IDLE_A) {
            b.state = FDGN_BANK_CHARGING;
        } else if (bank.current_a < -BANK_IDLE_A) {
            b.state = FDGN_BANK_DISCHARGING;
        }
        if (b.state != FDGN_BANK_IDLE && isfinite(bank.hours) && bank.hours >= 0.0f) {
            const float m = bank.hours * 60.0f;
            b.minutes_left = (m >= 65534.0f) ? 0xFFFEu : (uint16_t)(m + 0.5f);
        }
    }
    fdgn_encode_bank_b(&b, out);
    send(FDGN_BANK_B, out);
}
#endif

/* ------------------------------------------------------------ Shore ---- */

#if CONFIG_FIREFLY_WD_ENABLED
static void publish_shore(bool pedestal)
{
    uint8_t out[FDGN_LEN];
    uint8_t lines = 0;
    uint8_t error = 0;
    for (uint8_t line = 1; line <= HUGHES_WD_MAX_LINES; line++) {
        hughes_wd_reading_t r;
        if (!hughes_wd_get_reading(line, &r)) {
            continue;
        }
        const fdgn_shore_line_t l = {
            .line = (uint8_t)(line - 1u),
            .volts = r.voltage_v,
            .amps = r.current_a,
            .watts = r.power_w,
            .hz = r.frequency_hz,
        };
        fdgn_encode_shore_line(&l, out);
        send(FDGN_SHORE_LINE, out);
        if (r.error_code != 0) {
            error = r.error_code;
        }
        lines++;
    }
    if (pedestal && lines > 0) {
        const fdgn_shore_pedestal_t p = { .line_count = lines, .error_code = error };
        fdgn_encode_shore_pedestal(&p, out);
        send(FDGN_SHORE_PEDESTAL, out);
    }
}
#endif

/* ------------------------------------------------------------ Solar ---- */

#if CONFIG_FIREFLY_SOLAR_ENABLED
static void publish_solar(void)
{
    if (!renogy_solar_configured()) {
        return;
    }
    uint8_t out[FDGN_LEN];
    renogy_solar_status_t st;
    const bool online = renogy_solar_get_status(&st) && renogy_solar_healthy();
    const fdgn_solar_a_t a = {
        .controller = 1,
        .online = online,
        .charge_state = online ? st.charge_state : FDGN_U8_NA,
        .battery_soc_pct = online ? st.battery_soc : FDGN_U8_NA,
        .battery_volts = online ? st.battery_voltage_v : NAN,
        .pv_volts = online ? st.pv_voltage_v : NAN,
    };
    fdgn_encode_solar_a(&a, out);
    send(FDGN_SOLAR_A, out);

    const fdgn_solar_b_t b = {
        .controller = 1,
        .pv_amps = online ? st.pv_current_a : NAN,
        .pv_watts = online ? (float)st.pv_power_w : NAN,
        .controller_temp_f = online ? renogy_c_to_f(st.controller_temp_c) : NAN,
        .battery_temp_f = online ? renogy_c_to_f(st.battery_temp_c) : NAN,
    };
    fdgn_encode_solar_b(&b, out);
    send(FDGN_SOLAR_B, out);
}
#endif

/* -------------------------------------------------------- Heartbeat ---- */

static void publish_heartbeat(void)
{
    uint8_t links = 0;
#if CONFIG_FIREFLY_BATTERY_ENABLED
    for (uint8_t slot = 0; slot < 3; slot++) {
        if (jbd_bms_slot_configured(slot) && jbd_bms_healthy(slot)) {
            links |= (uint8_t)(FDGN_LINK_PACK1 << slot);
        }
    }
#endif
#if CONFIG_FIREFLY_WD_ENABLED
    links |= hughes_wd_healthy() ? FDGN_LINK_WATCHDOG : 0u;
#endif
#if CONFIG_FIREFLY_SOLAR_ENABLED
    links |= renogy_solar_healthy() ? FDGN_LINK_SOLAR : 0u;
#endif
#if CONFIG_FIREFLY_EASYTOUCH_ENABLED
    links |= easytouch_client_healthy() ? FDGN_LINK_THERMOSTAT : 0u;
#endif

    uint8_t health = 0;
#if CONFIG_FIREFLY_GW_ESPNOW_ENABLED
    espnow_link_auth_stats_t as;
    espnow_link_get_auth_stats(&as);
    links |= gw_valve_node_fresh() ? FDGN_LINK_VALVE_NODE : 0u;
    health |= GW_HEALTH_ESPNOW_UP;
    health |= as.signed_enabled ? GW_HEALTH_SIGNED : 0u;
    health |= as.test_key ? GW_HEALTH_TEST_KEY : 0u;
#endif

    const uint32_t minutes = (uint32_t)(esp_timer_get_time() / 60000000LL);
    const fdgn_heartbeat_t hb = {
        .gateway_id = 1,
        .fw_major = GW_FW_MAJOR,
        .fw_minor = GW_FW_MINOR,
        .uptime_min = minutes >= 0xFFFEu ? 0xFFFEu : (uint16_t)minutes,
        .links = links,
        .health = health,
    };
    uint8_t out[FDGN_LEN];
    fdgn_encode_heartbeat(&hb, out);
    send(FDGN_GW_HEARTBEAT, out);
}

/* ------------------------------------------------------------- task ---- */

/*
 * One tick a second. Rates per the spec: HVAC status and shore lines every
 * 2 s; packs, bank, solar and heartbeat every 5 s, a second off the 2 s
 * phase; HVAC extras, pack detail and the pedestal every 10 s, riding their
 * group's tick. About 5 frames/s on average.
 */
static void publish_task(void *arg)
{
    (void)arg;
    TickType_t wake = xTaskGetTickCount();
    for (uint32_t t = 0;; t++) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(1000));
        const bool every2 = (t % 2u) == 0u;
        const bool every5 = (t % 5u) == 1u;
#if CONFIG_FIREFLY_EASYTOUCH_ENABLED
        if (every2) {
            publish_hvac((t % 10u) == 0u);    /* extras every 10 s */
        }
#endif
#if CONFIG_FIREFLY_WD_ENABLED
        if (every2) {
            publish_shore((t % 10u) == 4u);   /* pedestal every 10 s */
        }
#endif
#if CONFIG_FIREFLY_BATTERY_ENABLED
        if (every5) {
            publish_batteries((t % 10u) == 1u);   /* detail every 10 s */
        }
#endif
#if CONFIG_FIREFLY_SOLAR_ENABLED
        if (every5) {
            publish_solar();
        }
#endif
        if (every5) {
            publish_heartbeat();
        }
    }
}

esp_err_t gw_publish_start(void)
{
    if (!gw_can_can_transmit()) {
        ESP_LOGW(TAG, "CAN cannot transmit -- DGN publishing off");
        return ESP_ERR_INVALID_STATE;
    }
    if (xTaskCreate(publish_task, "gw_pub", 4096, NULL, 6, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "publishing 0FFC0-0FFCF on CAN (gateway fw v%u.%02u)", GW_FW_MAJOR, GW_FW_MINOR);
    return ESP_OK;
}

void gw_publish_report(void)
{
    ESP_LOGI(TAG, "DGN sent: hvac %" PRIu32 "/%" PRIu32 " packs %" PRIu32 "/%" PRIu32 "/%" PRIu32
                  " detail %" PRIu32 " bank %" PRIu32 "/%" PRIu32 " shore %" PRIu32 "/%" PRIu32
                  " solar %" PRIu32 "/%" PRIu32 " hb %" PRIu32 " | not queued %" PRIu32,
             s_sent[0x0], s_sent[0x1], s_sent[0x2], s_sent[0x3], s_sent[0x4], s_sent[0x8],
             s_sent[0x5], s_sent[0x9], s_sent[0x6], s_sent[0xC], s_sent[0x7], s_sent[0xB],
             s_sent[0xF], s_failed);
}
